/* VCL9 engine: worker pool, LRU heap, segment datasets, locks with deadlock detection, optimistic and pessimistic commits. See vcol9_engine.h. */
#include "v9os.h"
#include "vcol9_engine.h"

#include <dirent.h>
#include <math.h>
#include <stdarg.h>

static int seterr(int code, char *err, size_t n, const char *fmt, ...) {
    if (err && n) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, n, fmt, ap);
        va_end(ap);
    }
    return code;
}

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static uint64_t rand64(void) {
    static __thread uint64_t st;
    if (!st) {
        uint64_t seed = v9_random_seed();
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        st = seed ^ ((uint64_t)t.tv_nsec << 20) ^ ((uint64_t)v9_getpid() << 40) ^ (uint64_t)(uintptr_t)&st ^ 0x9E3779B97F4A7C15ull;
        if (!st) st = 1;
    }
    st ^= st << 13;
    st ^= st >> 7;
    st ^= st << 17;
    return st;
}

static void sleep_ms_f(double ms) {
    v9_sleep_ms(ms);
}

/* ================================================================= heap */
typedef struct HEntry {
    uint8_t *key;
    size_t klen;
    uint64_t hash;
    uint8_t *val;
    size_t vlen, size;
    int refs;
    int state;      /* 0 loading, 1 ready */
    int orphan;     /* too large to keep: freed on its last release */
    int borrowed;   /* val belongs to someone else (a cached string table of a V9File): never freed here */
    struct HEntry *hnext, *lprev, *lnext;
} HEntry;

#define HBUCKETS 4096
typedef struct {
    pthread_mutex_t m;
    pthread_cond_t c;
    HEntry *b[HBUCKETS];
    HEntry *head, *tail;     /* head = most recently used */
    uint64_t budget, used, entries, hits, misses, waits, evictions;
} Heap;

static uint64_t fnv(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static void heap_unlink_lru(Heap *h, HEntry *e) {
    if (e->lprev) e->lprev->lnext = e->lnext; else h->head = e->lnext;
    if (e->lnext) e->lnext->lprev = e->lprev; else h->tail = e->lprev;
    e->lprev = e->lnext = NULL;
}

static void heap_unlink_hash(Heap *h, HEntry *e) {
    HEntry **pp = &h->b[e->hash % HBUCKETS];
    while (*pp && *pp != e) pp = &(*pp)->hnext;
    if (*pp) *pp = e->hnext;
    e->hnext = NULL;
}

static void entry_free(HEntry *e) {
    free(e->key);
    if (!e->borrowed) free(e->val);
    free(e);
}

/* Called with the mutex held: drops unreferenced least-recently-used entries until the budget is met (all of them when all = 1). */
static void heap_evict(Heap *h, int all) {
    HEntry *e = h->tail;
    while (e && (all || h->used > h->budget)) {
        HEntry *prev = e->lprev;
        if (e->refs == 0) {
            heap_unlink_lru(h, e);
            heap_unlink_hash(h, e);
            h->used -= e->size;
            h->entries--;
            h->evictions += all ? 0 : 1;
            entry_free(e);
        }
        e = prev;
    }
}

typedef int (*Loader)(void *ctx, uint8_t **val, size_t *len, int *borrowed, char *err, size_t errlen);

/* Single-flight: when several workers want the same missing key, one loads it and the others wait. *out is pinned until heap_release. */
static int heap_get(Heap *h, const uint8_t *key, size_t klen, Loader load, void *ctx, HEntry **out, char *err, size_t errlen) {
    uint64_t hv = fnv(key, klen);
    HEntry *e = NULL;
    if (h) {
        int waited = 0;
        pthread_mutex_lock(&h->m);
        for (;;) {
            for (e = h->b[hv % HBUCKETS]; e; e = e->hnext)
                if (e->hash == hv && e->klen == klen && memcmp(e->key, key, klen) == 0) break;
            if (!e) break;
            if (e->state == 1) {
                e->refs++;
                heap_unlink_lru(h, e);
                e->lnext = h->head;
                if (h->head) h->head->lprev = e;
                h->head = e;
                if (!h->tail) h->tail = e;
                h->hits++;
                pthread_mutex_unlock(&h->m);
                *out = e;
                return 0;
            }
            if (!waited) { h->waits++; waited = 1; }
            pthread_cond_wait(&h->c, &h->m);
        }
    }
    e = calloc(1, sizeof *e);
    uint8_t *k = malloc(klen ? klen : 1);
    if (!e || !k) {
        free(e);
        free(k);
        if (h) pthread_mutex_unlock(&h->m);
        return seterr(V9E_ERR, err, errlen, "out of memory");
    }
    memcpy(k, key, klen);
    e->key = k; e->klen = klen; e->hash = hv; e->refs = 1;
    if (h) {
        e->hnext = h->b[hv % HBUCKETS];
        h->b[hv % HBUCKETS] = e;
        h->misses++;
        pthread_mutex_unlock(&h->m);
    } else {
        e->orphan = 1;
    }
    uint8_t *val = NULL;
    size_t vlen = 0;
    int borrowed = 0;
    int rc = load(ctx, &val, &vlen, &borrowed, err, errlen);
    if (h) pthread_mutex_lock(&h->m);
    if (rc) {
        if (h) {
            heap_unlink_hash(h, e);
            pthread_cond_broadcast(&h->c);
            pthread_mutex_unlock(&h->m);
        }
        entry_free(e);
        return rc;
    }
    e->val = val; e->vlen = vlen; e->size = vlen + klen + sizeof *e; e->state = 1; e->borrowed = borrowed;
    if (h) {
        if (e->size > h->budget) {
            heap_unlink_hash(h, e);
            e->orphan = 1;
        } else {
            e->lnext = h->head;
            if (h->head) h->head->lprev = e;
            h->head = e;
            if (!h->tail) h->tail = e;
            h->used += e->size;
            h->entries++;
            heap_evict(h, 0);
        }
        pthread_cond_broadcast(&h->c);
        pthread_mutex_unlock(&h->m);
    }
    *out = e;
    return 0;
}

/* A ready entry, pinned, or NULL (absent or still loading); never loads. */
static HEntry *heap_peek(Heap *h, const uint8_t *key, size_t klen) {
    if (!h) return NULL;
    uint64_t hv = fnv(key, klen);
    HEntry *e = NULL;
    pthread_mutex_lock(&h->m);
    for (e = h->b[hv % HBUCKETS]; e; e = e->hnext)
        if (e->hash == hv && e->klen == klen && memcmp(e->key, key, klen) == 0) break;
    if (e && e->state == 1) {
        e->refs++;
        heap_unlink_lru(h, e);
        e->lnext = h->head;
        if (h->head) h->head->lprev = e;
        h->head = e;
        if (!h->tail) h->tail = e;
        h->hits++;
    } else e = NULL;
    pthread_mutex_unlock(&h->m);
    return e;
}

static void heap_release(Heap *h, HEntry *e) {
    if (!h) { entry_free(e); return; }
    pthread_mutex_lock(&h->m);
    e->refs--;
    if (e->refs == 0 && e->orphan) {
        pthread_mutex_unlock(&h->m);
        entry_free(e);
        return;
    }
    if (e->refs == 0 && h->used > h->budget) heap_evict(h, 0);
    pthread_mutex_unlock(&h->m);
}

/* ================================================================= worker pool */
typedef struct Group { pthread_mutex_t m; pthread_cond_t c; uint32_t pending; } Group;
typedef struct Task { void (*fn)(void *, uint32_t); void *arg; Group *g; struct Task *next; } Task;
typedef struct Pool {
    pthread_mutex_t m;
    pthread_cond_t c;
    Task *head, *tail;
    int stop;
    uint32_t n;
    pthread_t *th;
    uint64_t ran;
} Pool;
typedef struct { Pool *p; uint32_t wid; } PoolArg;

static void *pool_main(void *a) {
    PoolArg *pa = a;
    Pool *p = pa->p;
    uint32_t wid = pa->wid;
    for (;;) {
        pthread_mutex_lock(&p->m);
        while (!p->head && !p->stop) pthread_cond_wait(&p->c, &p->m);
        if (!p->head) { pthread_mutex_unlock(&p->m); break; }
        Task *t = p->head;
        p->head = t->next;
        if (!p->head) p->tail = NULL;
        p->ran++;
        pthread_mutex_unlock(&p->m);
        t->fn(t->arg, wid);
        pthread_mutex_lock(&t->g->m);
        if (--t->g->pending == 0) pthread_cond_signal(&t->g->c);
        pthread_mutex_unlock(&t->g->m);
    }
    return NULL;
}

/* Runs fn(args + i * stride, worker) for i < count on the pool and waits for all of them. Must not be called from a pool thread. */
static int pool_run(Pool *p, void (*fn)(void *, uint32_t), void *args, size_t stride, uint32_t count) {
    if (!count) return 0;
    Task *ts = malloc(sizeof *ts * count);
    if (!ts) return -1;
    Group g = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, count};
    for (uint32_t i = 0; i < count; i++) {
        ts[i].fn = fn; ts[i].arg = (char *)args + i * stride; ts[i].g = &g; ts[i].next = NULL;
    }
    pthread_mutex_lock(&p->m);
    for (uint32_t i = 0; i < count; i++) {
        if (p->tail) p->tail->next = &ts[i]; else p->head = &ts[i];
        p->tail = &ts[i];
    }
    pthread_cond_broadcast(&p->c);
    pthread_mutex_unlock(&p->m);
    pthread_mutex_lock(&g.m);
    while (g.pending) pthread_cond_wait(&g.c, &g.m);
    pthread_mutex_unlock(&g.m);
    free(ts);
    return 0;
}

/* ================================================================= manifests */
typedef struct { char file[64]; uint64_t rows, bytes, off, len; } SegInfo;       /* len > 0: the segment is bytes [off, off + len) of the file (a segment of a container, SPEC section 15) */
typedef struct { uint64_t version; char *schema; SegInfo *segs; uint32_t nseg; } Manifest;

static void manifest_free(Manifest *m) {
    free(m->schema);
    free(m->segs);
    memset(m, 0, sizeof *m);
}

/* Opens a segment of the manifest: a whole file, or the byte range of a container. */
static V9File *open_seg(const char *dir, const SegInfo *s, char *err, size_t errlen) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, s->file);
    return s->len ? v9_open_range(p, s->off, s->len, 0, err, errlen) : v9_open_path(p, 0, err, errlen);
}

/* The cache identity of a segment: its file, and its offset when it is a byte range of a container (several segments share one file). */
static const char *seg_id(const SegInfo *s, char *buf) {
    if (!s->len) return s->file;
    snprintf(buf, 96, "%s@%llu", s->file, (unsigned long long)s->off);
    return buf;
}
#define SEGID(sg) seg_id(&(sg), (char[96]){0})

static void manifest_path(const char *dir, uint64_t v, char *out, size_t n) {
    snprintf(out, n, "%s/MANIFEST-%08llu.txt", dir, (unsigned long long)v);
}

/* Highest manifest version in dir (0 = none). */
static uint64_t latest_version(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    uint64_t best = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        unsigned long long v;
        char tail[8];
        if (sscanf(de->d_name, "MANIFEST-%8llu.%7s", &v, tail) == 2 && strcmp(tail, "txt") == 0 && strlen(de->d_name) == 21 && v > best) best = v;
    }
    closedir(d);
    return best;
}

static char *slurp(const char *path, size_t *len) {
    int fd = v9_open(path, O_RDONLY | O_BINARY);
    if (fd < 0) return NULL;
    V9Stat st;
    if (v9_fstat(fd, &st) || st.st_size > (int64_t)(64 << 20)) { close(fd); return NULL; }
    char *b = malloc((size_t)st.st_size + 1);
    if (!b) { close(fd); return NULL; }
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    b[got] = 0;
    if (len) *len = got;
    return b;
}

/* A segment name is "seg-" and letters, digits, '.', '_' and '-' only: no separator of either kind ('/' and '\\'), no drive or stream marker (':'), no ".." part. */
static int seg_name_ok(const char *f) {
    size_t n = strlen(f);
    if (n < 5 || n > 63 || strncmp(f, "seg-", 4) != 0 || strstr(f, "..")) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = f[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}

static int manifest_read(const char *dir, uint64_t v, Manifest *m, char *err, size_t errlen) {
    char path[1200];
    manifest_path(dir, v, path, sizeof path);
    char *txt = slurp(path, NULL);
    if (!txt) return seterr(V9E_ERR, err, errlen, "cannot read %s: %s", path, strerror(errno));
    memset(m, 0, sizeof *m);
    uint32_t cap = 0;
    int ok = 0;
    char *save = NULL;
    for (char *line = strtok_r(txt, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "VCOLDS ", 7) == 0) ok = 1;
        else if (strncmp(line, "version ", 8) == 0) m->version = strtoull(line + 8, NULL, 10);
        else if (strncmp(line, "schema", 6) == 0) {
            free(m->schema);
            m->schema = strdup(line[6] == ' ' ? line + 7 : "");
        } else if (strncmp(line, "seg ", 4) == 0) {
            char f[64];
            unsigned long long r, b, o = 0, l = 0;
            int nf = sscanf(line + 4, "%63s %llu %llu %llu %llu", f, &r, &b, &o, &l);
            if ((nf != 3 && nf != 5) || !seg_name_ok(f) || (nf == 5 && (l == 0 || o % 8))) { ok = 0; break; }
            if (m->nseg == cap) {
                cap = cap ? cap * 2 : 16;
                SegInfo *n = realloc(m->segs, cap * sizeof *n);
                if (!n) { ok = 0; break; }
                m->segs = n;
            }
            memcpy(m->segs[m->nseg].file, f, sizeof f);
            m->segs[m->nseg].rows = r; m->segs[m->nseg].bytes = b; m->segs[m->nseg].off = o; m->segs[m->nseg].len = l;
            m->nseg++;
        }
    }
    free(txt);
    if (!ok || m->version != v || !m->schema) {
        manifest_free(m);
        return seterr(V9E_ERR, err, errlen, "%s is not a valid manifest", path);
    }
    return 0;
}

static void fsync_dir(const char *dir) { v9_fsync_dir(dir); }

/* Creates MANIFEST-<version> if it does not exist: 0 created, 1 exists already, -1 error. */
static int manifest_cas(const char *dir, const Manifest *m, char *err, size_t errlen) {
    char tmp[1200], fin[1200];
    snprintf(tmp, sizeof tmp, "%s/.manifest-%016llx.tmp", dir, (unsigned long long)rand64());
    manifest_path(dir, m->version, fin, sizeof fin);
    FILE *f = v9_fopen_excl(tmp);
    if (!f) return seterr(-1, err, errlen, "cannot write %s: %s", tmp, strerror(errno));
    fprintf(f, "VCOLDS 1\nversion %llu\nschema %s\n", (unsigned long long)m->version, m->schema);
    for (uint32_t i = 0; i < m->nseg; i++) {
        fprintf(f, "seg %s %llu %llu", m->segs[i].file, (unsigned long long)m->segs[i].rows, (unsigned long long)m->segs[i].bytes);
        if (m->segs[i].len) fprintf(f, " %llu %llu", (unsigned long long)m->segs[i].off, (unsigned long long)m->segs[i].len);
        fprintf(f, "\n");
    }
    fflush(f);
    v9_fsync(fileno(f));
    if (fclose(f)) { unlink(tmp); return seterr(-1, err, errlen, "cannot write %s", tmp); }
    int rc = 0;
    if (v9_link(tmp, fin) != 0) rc = errno == EEXIST ? 1 : seterr(-1, err, errlen, "cannot commit %s: %s", fin, strerror(errno));
    unlink(tmp);
    if (rc == 0) fsync_dir(dir);
    return rc;
}

int v9e_dataset_init(const char *dir, char *err, size_t errlen) {
    if (v9_mkdir(dir) != 0 && errno != EEXIST) return seterr(V9E_ERR, err, errlen, "cannot create %s: %s", dir, strerror(errno));
    if (latest_version(dir)) return 0;
    Manifest m = {1, (char *)"", NULL, 0};
    int rc = manifest_cas(dir, &m, err, errlen);
    return rc < 0 ? V9E_ERR : 0;
}

/* ---- merged-key columns (SPEC section 17): the hidden column name is "\0merge:" + JSON [[column, kind, minimum, radix(, nullable(, places))], ...] ---- */
#define MERGE_PFX "\0merge:"
#define MERGE_PFX_LEN 7
typedef struct { uint32_t col; char kind; int64_t mn, radix; int null, scale; } MComp;      /* null: code 0 is the null, the others are shifted by one */
typedef struct { uint32_t mcol, nc; MComp *c; } MGroup;
typedef struct { uint32_t ng; MGroup *g; } SegMerge;

static int is_merge_name(const char *n, uint32_t l) { return l > MERGE_PFX_LEN && memcmp(n, MERGE_PFX, MERGE_PFX_LEN) == 0; }

static const char *jws(const char *p, const char *e) { while (p < e && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) p++; return p; }

/* A JSON string at p (after the opening quote is checked) decoded to UTF-8 into buf (cap bytes); returns the position after the closing quote, or NULL. */
static const char *jstr(const char *p, const char *e, char *buf, size_t cap, size_t *outlen) {
    if (p >= e || *p != '"') return NULL;
    p++;
    size_t n = 0;
    while (p < e && *p != '"') {
        uint32_t cp;
        if (*p == '\\') {
            if (++p >= e) return NULL;
            switch (*p) {
            case '"': cp = '"'; break; case '\\': cp = '\\'; break; case '/': cp = '/'; break; case 'b': cp = 8; break; case 'f': cp = 12; break;
            case 'n': cp = 10; break; case 'r': cp = 13; break; case 't': cp = 9; break;
            case 'u': {
                if (e - p < 5) return NULL;
                cp = 0;
                for (int k = 1; k <= 4; k++) { char c = p[k]; cp = cp * 16 + (uint32_t)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99); }
                for (int k = 1; k <= 4; k++) { char c = p[k]; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return NULL; }
                p += 4;
                if (cp >= 0xD800 && cp < 0xDC00) {                                  /* a surrogate pair */
                    if (e - p < 7 || p[1] != '\\' || p[2] != 'u') return NULL;
                    uint32_t lo = 0;
                    for (int k = 3; k <= 6; k++) { char c = p[k]; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return NULL; lo = lo * 16 + (uint32_t)(c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10); }
                    if (lo < 0xDC00 || lo > 0xDFFF) return NULL;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) return NULL;
                break;
            }
            default: return NULL;
            }
            p++;
        } else { cp = (unsigned char)*p++; if (cp >= 0x80) { if (n + 1 > cap) return NULL; buf[n++] = (char)cp; continue; } }   /* raw UTF-8 bytes pass through */
        if (cp < 0x80) { if (n + 1 > cap) return NULL; buf[n++] = (char)cp; }
        else if (cp < 0x800) { if (n + 2 > cap) return NULL; buf[n++] = (char)(0xC0 | cp >> 6); buf[n++] = (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { if (n + 3 > cap) return NULL; buf[n++] = (char)(0xE0 | cp >> 12); buf[n++] = (char)(0x80 | ((cp >> 6) & 63)); buf[n++] = (char)(0x80 | (cp & 63)); }
        else { if (n + 4 > cap) return NULL; buf[n++] = (char)(0xF0 | cp >> 18); buf[n++] = (char)(0x80 | ((cp >> 12) & 63)); buf[n++] = (char)(0x80 | ((cp >> 6) & 63)); buf[n++] = (char)(0x80 | (cp & 63)); }
    }
    if (p >= e) return NULL;
    *outlen = n;
    return p + 1;
}

static const char *jint(const char *p, const char *e, int64_t *v) {
    int neg = 0;
    if (p < e && *p == '-') { neg = 1; p++; }
    if (p >= e || *p < '0' || *p > '9') return NULL;
    uint64_t x = 0;
    while (p < e && *p >= '0' && *p <= '9') { if (x > (UINT64_MAX - 9) / 10 || x > (uint64_t)INT64_MAX / 10) return NULL; x = x * 10 + (uint64_t)(*p - '0'); p++; }
    *v = neg ? -(int64_t)x : (int64_t)x;
    return p;
}

/* Reads the merged-key column `mcol` of file f into g. 0 when the name and the columns it names are valid (the checks of Table._parse_merges), else -1: the
 * caller then simply does not use the group (conditions on its columns stay as they are, which is always correct). */
static int merge_parse(V9File *f, uint32_t mcol, MGroup *g) {
    uint32_t l;
    const char *nm = v9_col_name(f, mcol, &l);
    memset(g, 0, sizeof *g);
    if (!is_merge_name(nm, l) || v9_col_dtype(f, mcol) != 8 || v9_col_kind(f, mcol) != V9_PLAIN || v9_col_valid(f, mcol) != V9_NO_COL) return -1;
    const char *p = nm + MERGE_PFX_LEN, *e = nm + l;
    uint32_t cap = 4;
    g->c = malloc(cap * sizeof *g->c);
    if (!g->c) return -1;
    g->mcol = mcol;
    p = jws(p, e);
    if (p >= e || *p != '[') goto bad;
    p = jws(p + 1, e);
    unsigned __int128 total = 1;
    while (p < e && *p == '[') {
        char name[512], kind[8];
        size_t nl, kl;
        int64_t mn, radix, flag = 0, scale = 0;
        int nint = 0;
        p = jws(p + 1, e);
        if (!(p = jstr(p, e, name, sizeof name, &nl))) goto bad;
        p = jws(p, e); if (p >= e || *p != ',') goto bad; p = jws(p + 1, e);
        if (!(p = jstr(p, e, kind, sizeof kind, &kl)) || kl != 1) goto bad;
        p = jws(p, e); if (p >= e || *p != ',') goto bad; p = jws(p + 1, e);
        if (!(p = jint(p, e, &mn))) goto bad;
        p = jws(p, e); if (p >= e || *p != ',') goto bad; p = jws(p + 1, e);
        if (!(p = jint(p, e, &radix))) goto bad;
        p = jws(p, e);
        if (p < e && *p == ',') { p = jws(p + 1, e); if (!(p = jint(p, e, &flag))) goto bad; nint++; p = jws(p, e); }
        if (p < e && *p == ',') { p = jws(p + 1, e); if (!(p = jint(p, e, &scale))) goto bad; nint++; p = jws(p, e); }
        if (p >= e || *p != ']') goto bad;
        p = jws(p + 1, e);
        int kmf = kind[0] == 'm' || kind[0] == 'f';
        if (!strchr("tbidmf", kind[0]) || (flag != 0 && flag != 1) || (kmf ? nint != 2 : nint > 1)) goto bad;
        if (radix < 1 || (kind[0] == 'b' && radix != 2 + flag) || ((kind[0] == 't' || kind[0] == 'b') && mn != 0)) goto bad;
        if ((kind[0] == 'm' && (scale < 0 || scale > 18)) || (kind[0] == 'f' && (scale < 0 || scale > 9))) goto bad;
        total *= (unsigned __int128)radix;
        if (total >= ((unsigned __int128)1 << 63)) goto bad;
        uint32_t ci = UINT32_MAX, nc = v9_ncols(f);
        for (uint32_t i = 0; i < nc; i++) { uint32_t cl; const char *cn = v9_col_name(f, i, &cl); if (cl == nl && memcmp(cn, name, nl) == 0) { ci = i; break; } }
        if (ci == UINT32_MAX || name[0] == 0) goto bad;
        int has_valid = v9_col_valid(f, ci) != V9_NO_COL;
        int ck = v9_col_kind(f, ci), dt = v9_col_dtype(f, ci), dscale = v9_col_scale(f, ci);
        if (kind[0] == 'd' ? has_valid : has_valid != (int)flag) goto bad;
        if (kind[0] == 't' && ck != V9_TEXT) goto bad;
        if (kind[0] == 'b' && ck != V9_BOOL) goto bad;
        if (kind[0] == 'i' && (ck != V9_PLAIN || dscale >= 0 || dt == 8 || dt == 9 || dt == 10 || dt == 11)) goto bad;
        if (kind[0] == 'd' && ck != V9_DATETIME) goto bad;
        if (kind[0] == 'm' && (ck != V9_PLAIN || dscale != (int)scale)) goto bad;
        if (kind[0] == 'f' && !((ck == V9_PLAIN && dt == 10 && dscale < 0) || ck == V9_SCALED)) goto bad;
        for (uint32_t k = 0; k < g->nc; k++) if (g->c[k].col == ci) goto bad;
        if (g->nc == cap) { cap *= 2; MComp *nn = realloc(g->c, cap * sizeof *nn); if (!nn) goto bad; g->c = nn; }
        g->c[g->nc++] = (MComp){ci, kind[0], mn, radix, (int)flag, (int)scale};
        if (p < e && *p == ',') p = jws(p + 1, e);
    }
    if (p >= e || *p != ']' || jws(p + 1, e) != e || g->nc < 2) goto bad;
    return 0;
bad:
    free(g->c);
    memset(g, 0, sizeof *g);
    return -1;
}

/* The merged-key groups of a segment (a group that does not parse is left out). */
static void segmerge_load(V9File *f, SegMerge *sm) {
    uint32_t nc = v9_ncols(f);
    sm->ng = 0; sm->g = NULL;
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t l;
        const char *n = v9_col_name(f, i, &l);
        if (!is_merge_name(n, l)) continue;
        MGroup g;
        if (merge_parse(f, i, &g) != 0) continue;
        MGroup *ng = realloc(sm->g, ((size_t)sm->ng + 1) * sizeof *ng);
        if (!ng) { free(g.c); continue; }
        sm->g = ng; sm->g[sm->ng++] = g;
    }
}

static void segmerge_free(SegMerge *sm) {
    if (!sm) return;
    for (uint32_t i = 0; i < sm->ng; i++) free(sm->g[i].c);
    free(sm->g);
    sm->g = NULL; sm->ng = 0;
}

/* Conditions on every column of a group become one equality on its key column. p[0..*n) are the segment's physical predicates. -1: no row can match. */
static int merge_rewrite(const SegMerge *sm, V9Pred *p, uint32_t *n) {
    for (uint32_t gi = 0; gi < sm->ng; gi++) {
        const MGroup *g = &sm->g[gi];
        uint32_t at[64];
        if (g->nc > 64) continue;
        int ok = 1;
        for (uint32_t k = 0; k < g->nc && ok; k++) {
            if (g->c[k].kind == 'f') { ok = 0; break; }                                   /* float components are rewritten by the Python layer only */
            uint32_t found = 0, cnt = 0;
            for (uint32_t j = 0; j < *n; j++) if (p[j].col == g->c[k].col) { found = j; cnt++; }
            if (cnt != 1 || p[found].op != 0 || p[found].is_float) ok = 0; else at[k] = found;
        }
        if (!ok) continue;
        uint64_t key = 0;
        for (uint32_t k = 0; k < g->nc; k++) {
            const MComp *c = &g->c[k];
            __int128 code;
            if (c->kind == 'd' && p[at[k]].i == INT64_MIN) { if (!c->null) return -1; code = 0; }            /* NaT: the null code */
            else {
                code = (__int128)p[at[k]].i - (c->kind == 't' || c->kind == 'b' ? 0 : c->mn) + (c->null ? 1 : 0);
                if (code < (c->null ? 1 : 0) || code >= c->radix) return -1;                              /* the value is outside the component's range: nothing matches */
            }
            key = key * (uint64_t)c->radix + (uint64_t)code;
        }
        uint32_t w = 0;
        for (uint32_t j = 0; j < *n; j++) {
            int drop = 0;
            for (uint32_t k = 0; k < g->nc; k++) if (at[k] == j) drop = 1;
            if (!drop) p[w++] = p[j];
        }
        p[w++] = (V9Pred){g->mcol, 0, (int64_t)key, 0.0, 0, 0, 0.0};
        *n = w;
    }
    return 0;
}

/* The schema of an open file as one token: hex name, dtype, itemsize, kind, param, validity per column. The name of a merged-key column keeps its components
 * and drops their minimum and radix, which differ from segment to segment (they come from that segment's own dictionaries). */
static char *schema_sig(V9File *f) {
    uint32_t n = v9_ncols(f);
    size_t cap = 64;
    for (uint32_t i = 0; i < n; i++) { uint32_t l; v9_col_name(f, i, &l); cap += 2 * (size_t)l + 64; }
    char *s = malloc(cap), *p = s;
    if (!s) return NULL;
    *p = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t l;
        const unsigned char *nm = (const unsigned char *)v9_col_name(f, i, &l);
        MGroup mg;
        if (is_merge_name((const char *)nm, l) && merge_parse(f, i, &mg) == 0) {
            p += sprintf(p, "merge");
            for (uint32_t c = 0; c < mg.nc; c++) p += sprintf(p, ":%u%c", mg.c[c].col, mg.c[c].kind);
            free(mg.c);
        } else for (uint32_t k = 0; k < l; k++) p += sprintf(p, "%02x", nm[k]);
        p += sprintf(p, ",%d,%d,%d,%d,%d,%d;", v9_col_dtype(f, i), v9_col_itemsize(f, i), v9_col_kind(f, i), (int)v9_col_param(f, i), v9_col_valid(f, i) != V9_NO_COL, v9_col_scale(f, i));
    }
    return s;
}

/* ================================================================= locks and deadlock detection */
#define MAXTX 256
#define MAXRES 256
typedef struct { int used; uint64_t id; int aborted; int waiting; } LTxn;
typedef struct { int used; char path[1024]; int owner; int count; char token[96]; } LRes;
static pthread_mutex_t lm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t lc = PTHREAD_COND_INITIALIZER;
static LTxn txs[MAXTX];
static LRes ress[MAXRES];
static uint64_t next_txn_id = 1, n_deadlocks, n_lock_waits;

int v9e_txn_begin(void) {
    pthread_mutex_lock(&lm);
    int slot = -1;
    for (int i = 0; i < MAXTX; i++)
        if (!txs[i].used) { slot = i; break; }
    if (slot >= 0) {
        txs[slot].used = 1; txs[slot].id = next_txn_id++; txs[slot].aborted = 0; txs[slot].waiting = -1;
    }
    pthread_mutex_unlock(&lm);
    return slot;
}

/* With lm held: the youngest transaction of a waits-for cycle through `start`, -1 when `start` is in no cycle. */
static int find_victim(int start) {
    int seen[MAXTX], ns = 0, cur = start;
    for (;;) {
        seen[ns++] = cur;
        int r = txs[cur].waiting;
        if (r < 0) return -1;
        int nxt = ress[r].owner;
        if (nxt < 0) return -1;
        if (nxt == start) {
            int v = seen[0];
            for (int i = 1; i < ns; i++) if (txs[seen[i]].id > txs[v].id) v = seen[i];
            return v;
        }
        for (int i = 0; i < ns; i++) if (seen[i] == nxt) return -1;
        if (ns >= MAXTX) return -1;
        cur = nxt;
    }
}

/* A lock file holds "<pid>:<txn>:<token>". It is stale when its process is gone. A holder that is alive is never evicted for being slow (a long compaction
 * may hold a lock for hours); only when the pid cannot be used, because the file names none or another host's process table is not ours, does age decide:
 * 10 minutes without a readable pid, a day with one. */
static int lockfile_stale(const char *path) {
    char buf[160] = {0};
    int fd = v9_open(path, O_RDONLY | O_BINARY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    V9Stat st;
    int have = v9_fstat(fd, &st) == 0;
    close(fd);
    long pid = n > 0 ? strtol(buf, NULL, 10) : 0;
    if (pid > 0) {
        if (pid != (long)v9_getpid() && v9_pid_gone(pid)) return 1;
        return have && time(NULL) - st.st_mtime > 24 * 3600;
    }
    return have && time(NULL) - st.st_mtime > 600;
}

static int file_lock(const char *key, const char *token, uint64_t deadline, char *err, size_t errlen) {
    char path[1100];
    snprintf(path, sizeof path, "%s/.lock", key);
    double delay = 0.2;
    for (;;) {
        int fd = v9_open(path, O_CREAT | O_EXCL | O_WRONLY | O_BINARY, 0666);
        if (fd >= 0) {
            ssize_t w = write(fd, token, strlen(token));
            close(fd);
            return w < 0 ? seterr(V9E_ERR, err, errlen, "cannot write %s", path) : 0;
        }
        if (!V9_EXCL_BUSY(errno)) return seterr(V9E_ERR, err, errlen, "cannot create %s: %s", path, strerror(errno));
        if (lockfile_stale(path)) { unlink(path); continue; }
        if (now_ms() > deadline) return seterr(V9E_TIMEOUT, err, errlen, "timeout waiting for the lock file %s", path);
        sleep_ms_f(delay);
        if (delay < 10) delay *= 1.5;
    }
}

static void file_unlock(const char *key, const char *token) {
    char path[1100], buf[160] = {0};
    snprintf(path, sizeof path, "%s/.lock", key);
    int fd = v9_open(path, O_RDONLY | O_BINARY);
    if (fd < 0) return;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n > 0 && strcmp(buf, token) == 0) unlink(path);
}

int v9e_lock(int txn, const char *dir, int timeout_ms, char *err, size_t errlen) {
    char key[1024], rp[PATH_MAX];
    if (txn < 0 || txn >= MAXTX) return seterr(V9E_ERR, err, errlen, "bad transaction");
    if (!v9_realpath(dir, rp)) return seterr(V9E_ERR, err, errlen, "cannot resolve %s: %s", dir, strerror(errno));
    if (strlen(rp) >= sizeof key) return seterr(V9E_ERR, err, errlen, "path too long");
    memcpy(key, rp, strlen(rp) + 1);
    uint64_t deadline = now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
    int waited = 0, slot = -1;
    pthread_mutex_lock(&lm);
    for (;;) {
        if (txs[txn].aborted) {
            txs[txn].aborted = 0;
            txs[txn].waiting = -1;
            pthread_mutex_unlock(&lm);
            return seterr(V9E_DEADLOCK, err, errlen, "transaction %llu aborted to break a deadlock", (unsigned long long)txs[txn].id);
        }
        int found = -1, freeslot = -1;
        for (int i = 0; i < MAXRES; i++) {
            if (ress[i].used && strcmp(ress[i].path, key) == 0) { found = i; break; }
            if (!ress[i].used && freeslot < 0) freeslot = i;
        }
        if (found >= 0 && ress[found].owner == txn) {
            ress[found].count++;
            pthread_mutex_unlock(&lm);
            return 0;
        }
        if (found < 0) {
            if (freeslot < 0) { pthread_mutex_unlock(&lm); return seterr(V9E_ERR, err, errlen, "too many locks"); }
            slot = freeslot;
            ress[slot].used = 1; ress[slot].owner = txn; ress[slot].count = 0;
            snprintf(ress[slot].path, sizeof ress[slot].path, "%s", key);
            snprintf(ress[slot].token, sizeof ress[slot].token, "%d:%d:%016llx", (int)v9_getpid(), txn, (unsigned long long)rand64());
            txs[txn].waiting = -1;
            break;
        }
        txs[txn].waiting = found;
        int victim = find_victim(txn);
        if (victim == txn) {
            txs[txn].waiting = -1;
            n_deadlocks++;
            pthread_mutex_unlock(&lm);
            return seterr(V9E_DEADLOCK, err, errlen, "deadlock: transaction %llu chosen as the victim waiting for %s", (unsigned long long)txs[txn].id, key);
        }
        if (victim >= 0) {
            txs[victim].aborted = 1;
            n_deadlocks++;
            pthread_cond_broadcast(&lc);
        }
        if (!waited) { n_lock_waits++; waited = 1; }
        uint64_t now = now_ms();
        if (now >= deadline) {
            txs[txn].waiting = -1;
            pthread_mutex_unlock(&lm);
            return seterr(V9E_TIMEOUT, err, errlen, "timeout waiting for %s", key);
        }
        uint64_t left = deadline - now;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t add = left < 20 ? left : 20;
        ts.tv_nsec += (long)(add * 1000000);
        ts.tv_sec += ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        pthread_cond_timedwait(&lc, &lm, &ts);
    }
    char token[96];
    snprintf(token, sizeof token, "%s", ress[slot].token);
    pthread_mutex_unlock(&lm);
    int rc = file_lock(key, token, deadline, err, errlen);
    pthread_mutex_lock(&lm);
    if (rc) {
        ress[slot].used = 0;
        pthread_cond_broadcast(&lc);
    } else {
        ress[slot].count = 1;
    }
    pthread_mutex_unlock(&lm);
    return rc;
}

void v9e_unlock_all(int txn) {
    if (txn < 0 || txn >= MAXTX) return;
    pthread_mutex_lock(&lm);
    for (int i = 0; i < MAXRES; i++) {
        if (ress[i].used && ress[i].owner == txn) {
            file_unlock(ress[i].path, ress[i].token);
            ress[i].used = 0;
        }
    }
    txs[txn].used = 0;
    txs[txn].waiting = -1;
    txs[txn].aborted = 0;
    pthread_cond_broadcast(&lc);
    pthread_mutex_unlock(&lm);
}

void v9e_lock_stats(uint64_t out[2]) {
    pthread_mutex_lock(&lm);
    out[0] = n_deadlocks;
    out[1] = n_lock_waits;
    pthread_mutex_unlock(&lm);
}

/* ================================================================= commit protocols */
static int publish_impl(const char *dir, const char *segpath, uint32_t nr, const uint64_t *offs, const uint64_t *lens, int pessimistic, int txn, int timeout_ms,
                        uint32_t max_retries, uint64_t *version, uint32_t *retries, char *err, size_t errlen) {
    int rc = 0, own = -1;
    char final_path[1200] = {0}, lockpath[1200];
    const char *cleanup = segpath;
    char *sig = NULL;
    Manifest cur = {0};
    uint64_t deadline = now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
    uint32_t tries = 0;
    if (retries) *retries = 0;

    uint32_t nnew = nr ? nr : 1;
    SegInfo *news = calloc(nnew, sizeof *news);
    if (!news) { unlink(segpath); return seterr(V9E_ERR, err, errlen, "out of memory"); }
    for (uint32_t i = 0; i < nnew; i++) {                          /* a plain file is one segment; a container's segments are listed as byte ranges of the one file */
        V9File *f = nr ? v9_open_range(segpath, offs[i], lens[i], 0, err, errlen) : v9_open_path(segpath, 0, err, errlen);
        char *sg = f ? schema_sig(f) : NULL;
        if (!f || !sg) { if (f) v9_close(f); free(sg); free(sig); free(news); unlink(segpath); return f ? seterr(V9E_ERR, err, errlen, "out of memory") : V9E_ERR; }
        news[i].rows = v9_nrows(f);
        v9_close(f);
        if (i == 0) sig = sg;
        else { int same = strcmp(sig, sg) == 0; free(sg); if (!same) { free(sig); free(news); unlink(segpath); return seterr(V9E_SCHEMA, err, errlen, "the segments of the container have different columns"); } }
        if (nr) { news[i].off = offs[i]; news[i].len = lens[i]; }
    }
    V9Stat st;
    if (v9_stat(segpath, &st)) { free(sig); free(news); unlink(segpath); return seterr(V9E_ERR, err, errlen, "cannot stat %s", segpath); }
    snprintf(final_path, sizeof final_path, "%s/seg-%016llx.vcol", dir, (unsigned long long)rand64());
    const char *base = strrchr(final_path, '/') + 1;
    for (uint32_t i = 0; i < nnew; i++) {
        snprintf(news[i].file, sizeof news[i].file, "%s", base);
        news[i].bytes = nr ? lens[i] : (uint64_t)st.st_size;
    }
    if (rename(segpath, final_path) != 0) { free(sig); free(news); unlink(segpath); return seterr(V9E_ERR, err, errlen, "cannot move %s into the dataset: %s", segpath, strerror(errno)); }
    cleanup = final_path;

    if (pessimistic) {
        if (txn < 0) { own = txn = v9e_txn_begin(); if (txn < 0) { rc = seterr(V9E_ERR, err, errlen, "too many transactions"); goto done; } }
        rc = v9e_lock(txn, dir, timeout_ms, err, errlen);
        if (rc) goto done;
    }
    snprintf(lockpath, sizeof lockpath, "%s/.lock", dir);
    for (;;) {
        uint64_t v = latest_version(dir);
        if (!v || manifest_read(dir, v, &cur, err, errlen)) { if (v) rc = V9E_ERR; else rc = seterr(V9E_ERR, err, errlen, "%s is not a dataset", dir); goto done; }
        if (cur.schema[0] && strcmp(cur.schema, sig) != 0) { rc = seterr(V9E_SCHEMA, err, errlen, "the segment's columns do not match the dataset's"); goto done; }
        if (!pessimistic) {                                           /* wait out a pessimistic holder; commits by others are fine */
            double d = 0.2;
            while (access(lockpath, F_OK) == 0 && !lockfile_stale(lockpath)) {
                if (now_ms() > deadline) { rc = seterr(V9E_TIMEOUT, err, errlen, "timeout waiting for the lock on %s", dir); goto done; }
                sleep_ms_f(d);
                if (d < 5) d *= 1.5;
            }
        }
        SegInfo *ns = malloc((cur.nseg + nnew) * sizeof *ns);
        char *sc = strdup(cur.schema[0] ? cur.schema : sig);
        if (!ns || !sc) { free(ns); free(sc); rc = seterr(V9E_ERR, err, errlen, "out of memory"); goto done; }
        if (cur.nseg) memcpy(ns, cur.segs, cur.nseg * sizeof *ns);
        memcpy(ns + cur.nseg, news, nnew * sizeof *ns);
        Manifest nm = {v + 1, sc, ns, cur.nseg + nnew};
        int c = manifest_cas(dir, &nm, err, errlen);
        free(ns);
        free(sc);
        if (c < 0) { rc = V9E_ERR; goto done; }
        manifest_free(&cur);
        if (c == 0) {
            if (version) *version = v + 1;
            cleanup = NULL;
            rc = 0;
            goto done;
        }
        tries++;
        if (retries) *retries = tries;
        if (tries > max_retries) { rc = seterr(V9E_CONFLICT, err, errlen, "gave up after %u lost commits", tries); goto done; }
        double cap = 0.05 * (tries < 40 ? tries : 40);
        sleep_ms_f((double)(rand64() % 1000) / 1000.0 * (cap > 5 ? 5 : cap) + 0.01);
    }
done:
    manifest_free(&cur);
    free(sig);
    free(news);
    if (cleanup) unlink(cleanup);
    if (own >= 0) v9e_unlock_all(own);
    return rc;
}

int v9e_publish(const char *dir, const char *segpath, int pessimistic, int txn, int timeout_ms, uint32_t max_retries,
                uint64_t *version, uint32_t *retries, char *err, size_t errlen) {
    return publish_impl(dir, segpath, 0, NULL, NULL, pessimistic, txn, timeout_ms, max_retries, version, retries, err, errlen);
}

int v9e_publish_ranges(const char *dir, const char *filepath, uint32_t nr, const uint64_t *offs, const uint64_t *lens, int pessimistic, int txn, int timeout_ms,
                       uint32_t max_retries, uint64_t *version, uint32_t *retries, char *err, size_t errlen) {
    if (!nr) { unlink(filepath); return seterr(V9E_ERR, err, errlen, "a container needs at least one segment"); }
    return publish_impl(dir, filepath, nr, offs, lens, pessimistic, txn, timeout_ms, max_retries, version, retries, err, errlen);
}

int v9e_vacuum(const char *dir, uint32_t keep, uint32_t *removed, char *err, size_t errlen) {
    if (keep < 1) keep = 1;
    uint64_t latest = latest_version(dir);
    if (!latest) return seterr(V9E_ERR, err, errlen, "%s is not a dataset", dir);
    uint64_t first = latest >= keep ? latest - keep + 1 : 1;
    size_t cap = 1 << 16, len = 0;
    char *live = malloc(cap);
    if (!live) return seterr(V9E_ERR, err, errlen, "out of memory");
    live[0] = 0;
    for (uint64_t v = first; v <= latest; v++) {
        Manifest m;
        if (manifest_read(dir, v, &m, NULL, 0)) continue;
        for (uint32_t i = 0; i < m.nseg; i++) {
            size_t l = strlen(m.segs[i].file) + 2;
            if (len + l + 1 > cap) { cap = (len + l) * 2; char *n = realloc(live, cap); if (!n) { free(live); manifest_free(&m); return seterr(V9E_ERR, err, errlen, "out of memory"); } live = n; }
            len += (size_t)sprintf(live + len, "|%s|", m.segs[i].file);
        }
        manifest_free(&m);
    }
    for (uint64_t v = 1; v < first; v++) {
        char p[1200];
        manifest_path(dir, v, p, sizeof p);
        unlink(p);
    }
    uint32_t n = 0;
    DIR *d = opendir(dir);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (l > 9 && strncmp(de->d_name, "seg-", 4) == 0 && strcmp(de->d_name + l - 5, ".vcol") == 0) {
            char pat[300], p[1200];
            snprintf(pat, sizeof pat, "|%s|", de->d_name);
            if (!strstr(live, pat)) {
                snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
                if (unlink(p) == 0) n++;
            }
        }
    }
    if (d) closedir(d);
    free(live);
    if (removed) *removed = n;
    return 0;
}

/* ================================================================= engine */
struct V9Engine {
    pthread_rwlock_t warm_lock;      /* queries hold the read side, v9e_warm the write side */
    char dir[1024];
    Manifest man;
    uint64_t *base;          /* first global row of each segment; base[nseg] = total */
    uint32_t workers;
    Pool pool;
    Heap *heap;
    V9File **handles;        /* [seg * workers + worker], opened by the worker that uses it */
    V9File *meta;            /* first segment, read for column metadata only */
    SegMerge *smg;           /* [seg]: the merged-key groups of each segment (they differ: radices come from the segment's own dictionaries) */
    uint32_t ncols;
    V9ColInfo *ci;           /* metadata of every column, built at open */
    pthread_t vthread;       /* background verification of every block (warm = lazy-verify) */
    int vstarted;
    int vstate;              /* 0 pending / not started, 1 every block verified, 2 corruption found (verr) */
    char verr[512];
    uint32_t *hidx, hmask;   /* open-addressing hash of the column names: index + 1, 0 = empty */
};

static V9File *handle(V9Engine *e, uint32_t seg, uint32_t wid, char *err, size_t errlen) {
    V9File **slot = &e->handles[(size_t)seg * e->workers + wid];
    if (!*slot) *slot = open_seg(e->dir, &e->man.segs[seg], err, errlen);
    return *slot;
}

V9Engine *v9e_open(const char *dir, uint32_t workers, uint64_t cache_bytes, uint64_t version, char *err, size_t errlen) {
    V9Engine *e = calloc(1, sizeof *e);
    if (!e) { seterr(0, err, errlen, "out of memory"); return NULL; }
    pthread_rwlock_init(&e->warm_lock, NULL);
    snprintf(e->dir, sizeof e->dir, "%s", dir);
    if (!workers) workers = (uint32_t)v9_ncpus();
    if (workers > 256) workers = 256;
    e->workers = workers;
    uint64_t v = version ? version : latest_version(dir);
    if (!v) { seterr(0, err, errlen, "%s is not a dataset", dir); free(e); return NULL; }
    if (manifest_read(dir, v, &e->man, err, errlen)) { free(e); return NULL; }
    e->base = calloc((size_t)e->man.nseg + 1, sizeof *e->base);
    e->handles = calloc((size_t)e->man.nseg * workers + 1, sizeof *e->handles);
    e->smg = calloc((size_t)e->man.nseg + 1, sizeof *e->smg);
    if (!e->base || !e->handles || !e->smg) goto fail;
    for (uint32_t i = 0; i < e->man.nseg; i++) {
        /* The manifest is plain text: its row counts size every output buffer, so each is checked against the segment itself (one open of its header). */
        V9File *sf = open_seg(dir, &e->man.segs[i], err, errlen);
        if (!sf) goto fail;
        uint64_t real = v9_nrows(sf);
        segmerge_load(sf, &e->smg[i]);
        v9_close(sf);
        if (real != e->man.segs[i].rows || e->base[i] > UINT64_MAX / 2 - real) { seterr(0, err, errlen, "row count differs from the manifest: segment %s", e->man.segs[i].file); goto fail; }
        e->base[i + 1] = e->base[i] + real;
    }
    if (e->man.nseg) {
        e->meta = open_seg(dir, &e->man.segs[0], err, errlen);
        if (!e->meta) goto fail;
        e->ncols = v9_ncols(e->meta);
        e->ci = calloc((size_t)e->ncols + 1, sizeof *e->ci);
        uint32_t cap = 8;
        while (cap < e->ncols * 2 + 2) cap <<= 1;
        e->hidx = calloc(cap, 4);
        if (!e->ci || !e->hidx) goto fail;
        e->hmask = cap - 1;
        for (uint32_t i = 0; i < e->ncols; i++) {
            V9ColInfo *o = &e->ci[i];
            o->index = i; o->valid = v9_col_valid(e->meta, i); o->count = v9_col_count(e->meta, i);
            o->kind = v9_col_kind(e->meta, i); o->dtype = v9_col_dtype(e->meta, i); o->itemsize = v9_col_itemsize(e->meta, i); o->param = v9_col_param(e->meta, i); o->scale = v9_col_scale(e->meta, i);
            uint32_t l;
            const char *n = v9_col_name(e->meta, i, &l);
            uint32_t h = (uint32_t)fnv((const uint8_t *)n, l) & e->hmask;
            while (e->hidx[h]) h = (h + 1) & e->hmask;
            e->hidx[h] = i + 1;
        }
    }
    if (cache_bytes) {
        e->heap = calloc(1, sizeof *e->heap);
        if (!e->heap) goto fail;
        pthread_mutex_init(&e->heap->m, NULL);
        pthread_cond_init(&e->heap->c, NULL);
        e->heap->budget = cache_bytes;
    }
    pthread_mutex_init(&e->pool.m, NULL);
    pthread_cond_init(&e->pool.c, NULL);
    e->pool.th = calloc(workers, sizeof(pthread_t));
    PoolArg *pa = calloc(workers, sizeof *pa);
    if (!e->pool.th || !pa) { free(pa); goto fail; }
    e->pool.n = 0;
    for (uint32_t i = 0; i < workers; i++) {
        pa[i].p = &e->pool; pa[i].wid = i;
        if (pthread_create(&e->pool.th[i], NULL, pool_main, &pa[i])) break;
        e->pool.n++;
    }
    /* the PoolArg array is kept alive in the pool for the thread's lifetime */
    e->pool.ran = 0;
    e->handles[(size_t)e->man.nseg * workers] = (V9File *)pa;     /* spare slot: owner of pa, freed in v9e_close */
    if (e->pool.n != workers) { seterr(0, err, errlen, "cannot start worker threads"); v9e_close(e); return NULL; }
    return e;
fail:
    {
        char why[512];                                                      /* a copy: the format below writes into the same buffer */
        snprintf(why, sizeof why, "%s", err && err[0] ? err : "out of memory");
        seterr(0, err, errlen, "cannot open the engine (%s)", why);
    }
    if (e->smg) for (uint32_t i = 0; i < e->man.nseg; i++) segmerge_free(&e->smg[i]);
    free(e->smg);
    free(e->base);
    free(e->handles);
    if (e->meta) v9_close(e->meta);
    free(e->heap);
    manifest_free(&e->man);
    free(e);
    return NULL;
}

void v9e_close(V9Engine *e) {
    if (!e) return;
    if (e->vstarted) pthread_join(e->vthread, NULL);
    pthread_mutex_lock(&e->pool.m);
    e->pool.stop = 1;
    pthread_cond_broadcast(&e->pool.c);
    pthread_mutex_unlock(&e->pool.m);
    for (uint32_t i = 0; i < e->pool.n; i++) pthread_join(e->pool.th[i], NULL);
    free(e->pool.th);
    free(e->handles[(size_t)e->man.nseg * e->workers]);
    for (size_t i = 0; i < (size_t)e->man.nseg * e->workers; i++) if (e->handles[i]) v9_close(e->handles[i]);
    free(e->handles);
    if (e->meta) v9_close(e->meta);
    if (e->heap) {
        heap_evict(e->heap, 1);
        free(e->heap);
    }
    pthread_rwlock_destroy(&e->warm_lock);
    if (e->smg) for (uint32_t i = 0; i < e->man.nseg; i++) segmerge_free(&e->smg[i]);
    free(e->smg);
    free(e->base);
    free(e->ci); free(e->hidx);
    manifest_free(&e->man);
    free(e);
}

uint64_t v9e_version(const V9Engine *e) { return e->man.version; }
uint64_t v9e_nrows(const V9Engine *e) { return e->base[e->man.nseg]; }
uint32_t v9e_nsegments(const V9Engine *e) { return e->man.nseg; }
uint64_t v9e_segment_rows(const V9Engine *e, uint32_t s) { return s < e->man.nseg ? e->man.segs[s].rows : 0; }
const char *v9e_segment_file(const V9Engine *e, uint32_t s) { return s < e->man.nseg ? e->man.segs[s].file : NULL; }

void v9e_stats(const V9Engine *e, uint64_t out[8]) {
    memset(out, 0, 8 * sizeof *out);
    if (e->heap) {
        Heap *h = e->heap;
        pthread_mutex_lock(&h->m);
        out[0] = h->hits; out[1] = h->misses; out[2] = h->waits; out[3] = h->evictions; out[4] = h->used; out[5] = h->entries; out[7] = h->budget;
        pthread_mutex_unlock(&h->m);
    }
    out[6] = e->pool.ran;
}

void v9e_cache_clear(V9Engine *e) {
    if (!e->heap) return;
    pthread_mutex_lock(&e->heap->m);
    heap_evict(e->heap, 1);
    pthread_mutex_unlock(&e->heap->m);
}

/* ---- fetch ---- */
static size_t pred_key(const char *file, const V9Pred *p, uint32_t n, uint8_t *k) {
    size_t o = (size_t)snprintf((char *)k, 80, "%s", file);
    k[o++] = 1; k[o++] = 'F';
    for (uint32_t i = 0; i < n; i++) {
        memcpy(k + o, &p[i].col, 4); o += 4;
        int32_t fl = p[i].is_float ? 1 : 0;
        memcpy(k + o, &fl, 4); o += 4;
        memcpy(k + o, &p[i].i, 8); o += 8;
        memcpy(k + o, &p[i].d, 8); o += 8;
        memcpy(k + o, &p[i].op, 4); o += 4;                       /* a range is a different question from an equality on its lower bound */
        memcpy(k + o, &p[i].i2, 8); o += 8;
        memcpy(k + o, &p[i].d2, 8); o += 8;
    }
    return o;
}

typedef struct { V9File *f; const V9Pred *p; uint32_t n; struct V9Engine *e; uint32_t seg; } FetchCtx;
static int fetch_load(void *ctx, uint8_t **val, size_t *len, int *borrowed, char *err, size_t errlen) {
    FetchCtx *c = ctx;
    *borrowed = 0;
    uint64_t *rows = NULL, cnt = 0;
    int done = 0;
    if (c->e && c->e->heap && c->n && c->n <= 16) {            /* every predicate column already decoded in the heap: scan that memory, no blocks are decoded */
        HEntry *held[16];
        const uint8_t *dec[16];
        uint32_t got = 0;
        for (; got < c->n; got++) {
            uint8_t key[96];
            size_t kl = (size_t)snprintf((char *)key, 80, "%s", SEGID(c->e->man.segs[c->seg]));
            key[kl++] = 1; key[kl++] = 'C';
            memcpy(key + kl, &c->p[got].col, 4); kl += 4;
            held[got] = heap_peek(c->e->heap, key, kl);
            if (!held[got]) break;
            dec[got] = held[got]->val;
        }
        if (got == c->n) {
            if (v9_fetch_dec(c->f, c->p, c->n, dec, &rows, &cnt, err, errlen)) { for (uint32_t i = 0; i < got; i++) heap_release(c->e->heap, held[i]); return V9E_ERR; }
            done = 1;
        }
        for (uint32_t i = 0; i < got; i++) heap_release(c->e->heap, held[i]);
    }
    if (!done && v9_fetch(c->f, c->p, c->n, &rows, &cnt, err, errlen)) return V9E_ERR;
    *val = (uint8_t *)rows;                           /* ownership passes to the heap entry (freed with free) */
    *len = (size_t)cnt * 8;
    return 0;
}

/* Local rows of one segment for the predicates, pinned in the heap (or private when there is no heap). */
static int seg_fetch(V9Engine *e, uint32_t seg, uint32_t wid, const V9Pred *p, uint32_t n, HEntry **ent, char *err, size_t errlen) {
    V9File *f = handle(e, seg, wid, err, errlen);
    if (!f) return V9E_ERR;
    uint8_t key[96 + 44 * 16];
    if (n > 16) return seterr(V9E_ERR, err, errlen, "at most 16 predicates");
    size_t kl = pred_key(SEGID(e->man.segs[seg]), p, n, key);
    FetchCtx c = {f, p, n, e, seg};
    return heap_get(e->heap, key, kl, fetch_load, &c, ent, err, errlen);
}

typedef struct {
    V9Engine *e; uint32_t seg, inner; const V9Pred *p; uint32_t n;
    uint64_t *rows; uint64_t cnt; int rc; char err[256];
} FetchJob;

static void fetch_task(void *a, uint32_t wid) {
    FetchJob *j = a;
    v9_set_thread_limit(j->inner);
    HEntry *ent;
    j->rc = seg_fetch(j->e, j->seg, wid, j->p, j->n, &ent, j->err, sizeof j->err);
    if (j->rc) return;
    j->cnt = ent->vlen / 8;
    j->rows = malloc(ent->vlen ? ent->vlen : 1);
    if (!j->rows) j->rc = seterr(V9E_ERR, j->err, sizeof j->err, "out of memory");
    else {
        uint64_t b = j->e->base[j->seg];
        const uint64_t *src = (const uint64_t *)(const void *)ent->val;
        for (uint64_t i = 0; i < j->cnt; i++) j->rows[i] = src[i] + b;
    }
    heap_release(j->e->heap, ent);
}

static uint32_t inner_threads(const V9Engine *e, uint32_t ntasks) {
    uint32_t par = ntasks < e->workers ? ntasks : e->workers;
    uint32_t t = par ? e->workers / par : 1;
    return t ? t : 1;
}

static int fetch_(V9Engine *e, const V9Pred *preds, uint32_t n, uint64_t **rows, uint64_t *count, char *err, size_t errlen) {
    uint32_t ns = e->man.nseg;
    *rows = NULL;
    *count = 0;
    FetchJob *jobs = calloc(ns ? ns : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    for (uint32_t i = 0; i < ns; i++) { jobs[i].e = e; jobs[i].seg = i; jobs[i].p = preds; jobs[i].n = n; jobs[i].inner = inner_threads(e, ns); }
    pool_run(&e->pool, fetch_task, jobs, sizeof *jobs, ns);
    int rc = 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < ns; i++) {
        if (jobs[i].rc && !rc) rc = seterr(jobs[i].rc, err, errlen, "%s", jobs[i].err);
        total += jobs[i].cnt;
    }
    if (!rc) {
        uint64_t *out = malloc(total ? total * 8 : 1);
        if (!out) rc = seterr(V9E_ERR, err, errlen, "out of memory");
        else {
            uint64_t o = 0;
            for (uint32_t i = 0; i < ns; i++) { if (jobs[i].cnt) memcpy(out + o, jobs[i].rows, jobs[i].cnt * 8); o += jobs[i].cnt; }
            *rows = out;
            *count = total;
        }
    }
    for (uint32_t i = 0; i < ns; i++) free(jobs[i].rows);
    free(jobs);
    return rc;
}

static int fetch_jobs_(V9Engine *e, uint32_t nj, const uint32_t *segs, const V9Pred *preds, const uint32_t *npreds, uint64_t **rows, uint64_t *counts, char *err, size_t errlen) {
    FetchJob *jobs = calloc(nj ? nj : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    uint32_t o = 0;
    for (uint32_t i = 0; i < nj; i++) {
        if (segs[i] >= e->man.nseg) { free(jobs); return seterr(V9E_ERR, err, errlen, "no such segment"); }
        jobs[i].e = e; jobs[i].seg = segs[i]; jobs[i].p = preds + o; jobs[i].n = npreds[i]; jobs[i].inner = inner_threads(e, nj);
        o += npreds[i];
    }
    pool_run(&e->pool, fetch_task, jobs, sizeof *jobs, nj);
    int rc = 0;
    for (uint32_t i = 0; i < nj; i++) {
        if (jobs[i].rc && !rc) rc = seterr(jobs[i].rc, err, errlen, "%s", jobs[i].err);
        rows[i] = jobs[i].rows;
        counts[i] = jobs[i].cnt;
    }
    if (rc) for (uint32_t i = 0; i < nj; i++) { free(rows[i]); rows[i] = NULL; counts[i] = 0; }
    free(jobs);
    return rc;
}

/* ---- take and column reads ---- */
typedef struct { V9File *f; uint32_t col; uint64_t bytes; } ColCtx;

static int col_load(void *ctx, uint8_t **val, size_t *len, int *borrowed, char *err, size_t errlen) {
    ColCtx *c = ctx;
    *borrowed = 0;
    uint8_t *b = malloc(c->bytes ? c->bytes : 1);
    if (!b) return seterr(V9E_ERR, err, errlen, "out of memory");
    if (v9_read_column(c->f, c->col, b, c->bytes, err, errlen)) { free(b); return V9E_ERR; }
    *val = b;
    *len = (size_t)c->bytes;
    return 0;
}


typedef struct { V9Engine *e; uint32_t seg, col; const uint64_t *rows; uint64_t n; void *out; int rc; char err[256]; } TakeJob;

static void take_task(void *a, uint32_t wid) {
    TakeJob *j = a;
    v9_set_thread_limit(1);
    if (!j->n) return;
    V9File *f = handle(j->e, j->seg, wid, j->err, sizeof j->err);
    if (!f) { j->rc = V9E_ERR; return; }
    uint64_t *loc = malloc(j->n * 8);
    if (!loc) { j->rc = seterr(V9E_ERR, j->err, sizeof j->err, "out of memory"); return; }
    uint64_t b = j->e->base[j->seg];
    for (uint64_t i = 0; i < j->n; i++) loc[i] = j->rows[i] - b;
    uint64_t isz = (uint64_t)v9_col_itemsize(f, j->col);
    if (j->e->heap) {                                /* a selection spread over at least half of the column's blocks: the decoded column is cached in the heap and indexed */
        uint64_t bv = 65536 / isz, nrows = j->e->man.segs[j->seg].rows, nblk = (nrows + bv - 1) / bv, touched = 0, last = UINT64_MAX;
        for (uint64_t i = 0; i < j->n; i++) { uint64_t bk = loc[i] / bv; if (bk != last) { touched++; last = bk; } }
        if (touched * 2 >= nblk && nrows * isz <= j->e->heap->budget / 4) {
            uint8_t key[96];
            size_t kl = (size_t)snprintf((char *)key, 80, "%s", SEGID(j->e->man.segs[j->seg]));
            key[kl++] = 1; key[kl++] = 'C';
            memcpy(key + kl, &j->col, 4); kl += 4;
            ColCtx cc = {f, j->col, nrows * isz};
            HEntry *ent;
            j->rc = heap_get(j->e->heap, key, kl, col_load, &cc, &ent, j->err, sizeof j->err);
            if (j->rc) { free(loc); return; }
            for (uint64_t i = 0; i < j->n; i++) memcpy((char *)j->out + i * isz, ent->val + loc[i] * isz, isz);
            heap_release(j->e->heap, ent);
            free(loc);
            return;
        }
    }
    if (v9_take(f, j->col, loc, j->n, j->out, j->n * isz, j->err, sizeof j->err)) j->rc = V9E_ERR;
    free(loc);
}

static int take_(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, char *err, size_t errlen) {
    if (!e->meta || col >= e->ncols) return seterr(V9E_ERR, err, errlen, "no such column");
    uint64_t isz = (uint64_t)v9_col_itemsize(e->meta, col);
    if (out_bytes != n * isz) return seterr(V9E_ERR, err, errlen, "output buffer has the wrong size");
    uint32_t ns = e->man.nseg;
    TakeJob *jobs = calloc(ns ? ns : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    uint64_t i = 0;
    for (uint32_t s = 0; s < ns; s++) {
        uint64_t lo = i;
        while (i < n && rows[i] < e->base[s + 1]) {
            if (rows[i] < e->base[s] || (i > lo && rows[i] < rows[i - 1])) { free(jobs); return seterr(V9E_ERR, err, errlen, "rows must be ascending"); }
            i++;
        }
        jobs[s].e = e; jobs[s].seg = s; jobs[s].col = col; jobs[s].rows = rows + lo; jobs[s].n = i - lo; jobs[s].out = (char *)out + lo * isz;
    }
    if (i != n) { free(jobs); return seterr(V9E_ERR, err, errlen, "row id beyond the dataset"); }
    pool_run(&e->pool, take_task, jobs, sizeof *jobs, ns);
    int rc = 0;
    for (uint32_t s = 0; s < ns; s++) if (jobs[s].rc && !rc) rc = seterr(jobs[s].rc, err, errlen, "%s", jobs[s].err);
    free(jobs);
    return rc;
}

typedef struct { V9Engine *e; uint32_t seg, col; uint64_t isz; void *out; int rc; char err[256]; } ColJob;
static void col_task(void *a, uint32_t wid) {
    ColJob *j = a;
    v9_set_thread_limit(1);
    V9Engine *e = j->e;
    V9File *f = handle(e, j->seg, wid, j->err, sizeof j->err);
    if (!f) { j->rc = V9E_ERR; return; }
    uint64_t bytes = e->man.segs[j->seg].rows * j->isz;
    if (!e->heap) {
        if (v9_read_column(f, j->col, j->out, bytes, j->err, sizeof j->err)) j->rc = V9E_ERR;
        return;
    }
    uint8_t key[96];
    size_t kl = (size_t)snprintf((char *)key, 80, "%s", SEGID(e->man.segs[j->seg]));
    key[kl++] = 1; key[kl++] = 'C';
    memcpy(key + kl, &j->col, 4); kl += 4;
    ColCtx c = {f, j->col, bytes};
    HEntry *ent;
    j->rc = heap_get(e->heap, key, kl, col_load, &c, &ent, j->err, sizeof j->err);
    if (j->rc) return;
    memcpy(j->out, ent->val, bytes);
    heap_release(e->heap, ent);
}

static int read_column_(V9Engine *e, uint32_t col, void *out, uint64_t out_bytes, char *err, size_t errlen) {
    if (!e->meta || col >= e->ncols) return seterr(V9E_ERR, err, errlen, "no such column");
    uint64_t isz = (uint64_t)v9_col_itemsize(e->meta, col);
    if (out_bytes != e->base[e->man.nseg] * isz) return seterr(V9E_ERR, err, errlen, "output buffer has the wrong size");
    uint32_t ns = e->man.nseg;
    ColJob *jobs = calloc(ns ? ns : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    for (uint32_t s = 0; s < ns; s++) { jobs[s].e = e; jobs[s].seg = s; jobs[s].col = col; jobs[s].isz = isz; jobs[s].out = (char *)out + e->base[s] * isz; }
    pool_run(&e->pool, col_task, jobs, sizeof *jobs, ns);
    int rc = 0;
    for (uint32_t s = 0; s < ns; s++) if (jobs[s].rc && !rc) rc = seterr(jobs[s].rc, err, errlen, "%s", jobs[s].err);
    free(jobs);
    return rc;
}

/* ---- text: string tables shared through the heap, lookups and gathers in C ---- */
typedef struct { V9File *f; uint32_t col; } TextCtx;
static int text_load(void *ctx, uint8_t **val, size_t *len, int *borrowed, char *err, size_t errlen) {
    TextCtx *c = ctx;
    const uint8_t *blob;
    uint64_t n;
    if (v9_text_table(c->f, c->col, &blob, &n, err, errlen)) return V9E_ERR;
    *val = (uint8_t *)(uintptr_t)blob;                  /* owned by the V9File, immutable once built, valid until the engine closes */
    *len = (size_t)n;
    *borrowed = 1;
    return 0;
}

/* The verified string table (count + 1 u32 offsets, then the UTF-8 bytes) of one segment, pinned until heap_release. */
static int seg_text(V9Engine *e, uint32_t seg, uint32_t col, uint32_t wid, HEntry **ent, uint32_t *count, char *err, size_t errlen) {
    V9File *f = handle(e, seg, wid, err, errlen);
    if (!f) return V9E_ERR;
    uint8_t key[96];
    size_t kl = (size_t)snprintf((char *)key, 80, "%s", SEGID(e->man.segs[seg]));
    key[kl++] = 1; key[kl++] = 'T';
    memcpy(key + kl, &col, 4); kl += 4;
    TextCtx c = {f, col};
    *count = v9_col_count(f, col);
    return heap_get(e->heap, key, kl, text_load, &c, ent, err, errlen);
}

/* mode 0: the id of the key, -1 when it is not in the table; 1: the id of the first string >= key; 2: of the first string > key; skip: nothing to look up */
typedef struct { V9Engine *e; uint32_t seg, col; const uint8_t *key; uint64_t klen; int64_t idx; int rc; char err[256]; int mode, skip; } FindJob;

static void find_task(void *a, uint32_t wid) {
    FindJob *j = a;
    v9_set_thread_limit(1);
    HEntry *ent;
    uint32_t cnt;
    j->idx = -1;
    if (j->skip) return;
    j->rc = seg_text(j->e, j->seg, j->col, wid, &ent, &cnt, j->err, sizeof j->err);
    if (j->rc) return;
    const uint8_t *raw = ent->val, *body = raw + 4ull * (cnt + 1ull);
    uint64_t lo = 0, hi = cnt;
    while (lo < hi) {
        uint64_t mid = (lo + hi) / 2;
        uint32_t a0, b0;
        memcpy(&a0, raw + 4 * mid, 4);
        memcpy(&b0, raw + 4 * (mid + 1), 4);
        uint64_t l = b0 - a0, m = l < j->klen ? l : j->klen;
        int d = memcmp(body + a0, j->key, (size_t)m);
        if (d == 0) d = l < j->klen ? -1 : l > j->klen;
        if (d < 0) lo = mid + 1; else hi = mid;
    }
    int eq = 0;
    if (lo < cnt) {
        uint32_t a0, b0;
        memcpy(&a0, raw + 4 * lo, 4);
        memcpy(&b0, raw + 4 * (lo + 1), 4);
        eq = b0 - a0 == j->klen && memcmp(body + a0, j->key, (size_t)j->klen) == 0;
    }
    j->idx = j->mode == 0 ? (eq ? (int64_t)lo : -1) : (int64_t)lo + (j->mode == 2 && eq);
    heap_release(j->e->heap, ent);
}

static int text_find_(V9Engine *e, uint32_t col, const uint8_t *key, uint64_t klen, int64_t *idx, char *err, size_t errlen) {
    uint32_t ns = e->man.nseg;
    FindJob *jobs = calloc(ns ? ns : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    for (uint32_t s = 0; s < ns; s++) { jobs[s].e = e; jobs[s].seg = s; jobs[s].col = col; jobs[s].key = key; jobs[s].klen = klen; }
    pool_run(&e->pool, find_task, jobs, sizeof *jobs, ns);
    int rc = 0;
    for (uint32_t s = 0; s < ns; s++) {
        if (jobs[s].rc && !rc) rc = seterr(jobs[s].rc, err, errlen, "%s", jobs[s].err);
        idx[s] = jobs[s].idx;
    }
    free(jobs);
    return rc;
}

typedef struct {
    V9Engine *e; uint32_t seg, col; const uint64_t *rows; uint64_t n;
    uint64_t *off;          /* global output offsets, n_total + 1 entries */
    uint64_t first;         /* index of this segment's first row in the output */
    uint8_t *data;
    uint64_t base;          /* byte offset of this segment's strings in data */
    uint64_t *rel;          /* n + 1 cumulative lengths within the segment */
    uint32_t *ids;          /* byte offset of each row's string in the string table's body */
    HEntry *ent;
    uint32_t cnt;
    int rc; char err[256];
} TextJob;

static void text_len_task(void *a, uint32_t wid) {
    TextJob *j = a;
    v9_set_thread_limit(1);
    if (!j->n) return;
    j->rc = seg_text(j->e, j->seg, j->col, wid, &j->ent, &j->cnt, j->err, sizeof j->err);
    if (j->rc) return;
    V9File *f = handle(j->e, j->seg, wid, j->err, sizeof j->err);
    uint64_t isz = (uint64_t)v9_col_itemsize(f, j->col);
    uint8_t *raw = malloc(j->n * isz);
    j->ids = malloc(j->n * 4);
    j->rel = malloc((j->n + 1) * 8);
    uint64_t *loc = malloc(j->n * 8);
    if (!raw || !j->ids || !j->rel || !loc) { j->rc = seterr(V9E_ERR, j->err, sizeof j->err, "out of memory"); free(raw); free(loc); return; }
    uint64_t b = j->e->base[j->seg];
    for (uint64_t i = 0; i < j->n; i++) loc[i] = j->rows[i] - b;
    if (v9_take(f, j->col, loc, j->n, raw, j->n * isz, j->err, sizeof j->err)) j->rc = V9E_ERR;
    free(loc);
    if (!j->rc) {
        const uint8_t *tab = j->ent->val;
        j->rel[0] = 0;
        for (uint64_t i = 0; i < j->n && !j->rc; i++) {
            uint64_t id = isz == 1 ? raw[i] : isz == 2 ? ((const uint16_t *)(const void *)raw)[i] : isz == 4 ? ((const uint32_t *)(const void *)raw)[i] : 0;
            if (id >= j->cnt) { j->rc = seterr(V9E_ERR, j->err, sizeof j->err, "text id out of range"); break; }
            uint32_t a0, b0;
            memcpy(&a0, tab + 4 * id, 4);
            memcpy(&b0, tab + 4 * (id + 1), 4);
            j->ids[i] = a0;
            j->rel[i + 1] = j->rel[i] + (b0 - a0);
        }
    }
    free(raw);
}

static void text_copy_task(void *a, uint32_t wid) {
    (void)wid;
    TextJob *j = a;
    if (!j->n || j->rc) return;
    const uint8_t *tab = j->ent->val, *body = tab + 4ull * (j->cnt + 1ull);
    /* the strings sit in value order, so consecutive rows read scattered places: the start of a row a few steps ahead is fetched while the current one is copied */
    enum { AHEAD = 6 };
    for (uint64_t i = 0; i < j->n; i++) {
        if (i + AHEAD < j->n) { const uint8_t *q = body + j->ids[i + AHEAD]; __builtin_prefetch(q, 0, 0); __builtin_prefetch(q + 64, 0, 0); }
        memcpy(j->data + j->base + j->rel[i], body + j->ids[i], j->rel[i + 1] - j->rel[i]);
        j->off[j->first + i] = j->base + j->rel[i];
    }
}

static int take_text_(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, uint64_t **offsets, uint8_t **data, uint64_t *data_len, char *err, size_t errlen) {
    *offsets = NULL; *data = NULL; *data_len = 0;
    if (!e->meta || col >= e->ncols) return seterr(V9E_ERR, err, errlen, "no such column");
    uint32_t ns = e->man.nseg;
    TextJob *jobs = calloc(ns ? ns : 1, sizeof *jobs);
    if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
    uint64_t i = 0;
    for (uint32_t s = 0; s < ns; s++) {
        uint64_t lo = i;
        while (i < n && rows[i] < e->base[s + 1]) {
            if (rows[i] < e->base[s] || (i > lo && rows[i] < rows[i - 1])) { free(jobs); return seterr(V9E_ERR, err, errlen, "rows must be ascending"); }
            i++;
        }
        jobs[s].e = e; jobs[s].seg = s; jobs[s].col = col; jobs[s].rows = rows + lo; jobs[s].n = i - lo; jobs[s].first = lo;
    }
    if (i != n) { free(jobs); return seterr(V9E_ERR, err, errlen, "row id beyond the dataset"); }
    pool_run(&e->pool, text_len_task, jobs, sizeof *jobs, ns);
    int rc = 0;
    uint64_t total = 0;
    for (uint32_t s = 0; s < ns; s++) {
        if (jobs[s].rc && !rc) rc = seterr(jobs[s].rc, err, errlen, "%s", jobs[s].err);
        jobs[s].base = total;
        if (!jobs[s].rc && jobs[s].n) total += jobs[s].rel[jobs[s].n];
    }
    uint64_t *off = NULL;
    uint8_t *buf = NULL;
    if (!rc) {
        off = malloc((n + 1) * 8);
        buf = malloc(total ? total : 1);
        if (!off || !buf) rc = seterr(V9E_ERR, err, errlen, "out of memory");
        else {
            for (uint32_t s = 0; s < ns; s++) { jobs[s].off = off; jobs[s].data = buf; }
            pool_run(&e->pool, text_copy_task, jobs, sizeof *jobs, ns);
            off[n] = total;
        }
    }
    for (uint32_t s = 0; s < ns; s++) {
        if (jobs[s].ent) heap_release(e->heap, jobs[s].ent);
        free(jobs[s].ids);
        free(jobs[s].rel);
    }
    free(jobs);
    if (rc) { free(off); free(buf); return rc; }
    *offsets = off; *data = buf; *data_len = total;
    return 0;
}

/* ---- logical values: scaled doubles and null masks decoded in C ---- */
static int logical_(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, uint8_t *mask, char *err, size_t errlen) {
    if (!e->meta || col >= e->ncols) return seterr(V9E_ERR, err, errlen, "no such column");
    int kind = v9_col_kind(e->meta, col);
    uint64_t total = rows ? n : e->base[e->man.nseg];
    uint64_t isz = (uint64_t)v9_col_itemsize(e->meta, col);
    int scaled = kind == V9_SCALED;
    if (out_bytes != total * (scaled ? 8 : isz)) return seterr(V9E_ERR, err, errlen, "output buffer has the wrong size");
    if (kind == V9_TEXT) return seterr(V9E_ERR, err, errlen, "text columns are read with v9e_take_text");
    int64_t *phys = scaled ? malloc(total * 8 + 8) : NULL;
    if (scaled && !phys) return seterr(V9E_ERR, err, errlen, "out of memory");
    void *dst = scaled ? (void *)phys : out;
    int rc = rows ? take_(e, col, rows, n, dst, total * isz, err, errlen) : read_column_(e, col, dst, total * isz, err, errlen);
    if (!rc && scaled) {
        double p = 1.0, *o = out;
        for (int32_t k = v9_col_param(e->meta, col); k > 0; k--) p *= 10.0;
        for (uint64_t i = 0; i < total; i++) o[i] = (double)phys[i] / p;
    }
    free(phys);
    uint32_t vc = v9_col_valid(e->meta, col);
    if (!rc && mask && vc != V9_NO_COL) {
        rc = rows ? take_(e, vc, rows, n, mask, total, err, errlen) : read_column_(e, vc, mask, total, err, errlen);
        if (!rc) for (uint64_t i = 0; i < total; i++) mask[i] = mask[i] == 0;      /* 1 = null, as NumPy masks */
    }
    return rc;
}

/* ---- column metadata and queries by name ---- */
uint32_t v9e_ncols(const V9Engine *e) { return e->ncols; }
const char *v9e_col_name(const V9Engine *e, uint32_t i, uint32_t *len) {
    if (!e->meta || i >= e->ncols) { *len = 0; return NULL; }
    return v9_col_name(e->meta, i, len);
}
int v9e_col_find(const V9Engine *e, const char *name, uint32_t len, V9ColInfo *o) {
    if (!e->meta) return -1;
    uint32_t h = (uint32_t)fnv((const uint8_t *)name, len) & e->hmask;
    while (e->hidx[h]) {
        uint32_t i = e->hidx[h] - 1, l;
        const char *n = v9_col_name(e->meta, i, &l);
        if (l == len && !memcmp(n, name, len)) { *o = e->ci[i]; return 0; }
        h = (h + 1) & e->hmask;
    }
    return -1;
}


/* ---- datetimes: ISO 8601 text and unit conversion, like NumPy's datetime64 (Y M W D h m s ms us ns since 1970-01-01) */
static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(int64_t z, int64_t *y, int *m, int *d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, yy = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yy + (*m <= 2);
}
static const int64_t UNIT_NS[10] = {0, 0, 7ll * 86400000000000ll, 86400000000000ll, 3600000000000ll, 60000000000ll, 1000000000ll, 1000000ll, 1000ll, 1ll};
static int64_t floordiv(int64_t a, int64_t b) { int64_t q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }

/* value in unit `from` -> unit `to`, truncating towards -infinity when the target is coarser; -1 on overflow. NaT stays NaT. */
static int time_convert(int64_t v, int from, int to, int64_t *out) {
    if (v == INT64_MIN || from == to) { *out = v; return 0; }
    int64_t months;
    if (from <= 1) months = from == 0 ? v * 12 : v;                         /* Y or M */
    else months = 0;
    if (from <= 1 && to <= 1) { *out = to == 0 ? floordiv(months, 12) : months; return 0; }
    if (from <= 1) {                                                        /* calendar unit -> finer: first day of the period */
        int64_t y = floordiv(months, 12);
        int m = (int)(months - y * 12) + 1;
        int64_t days = days_from_civil(1970 + y, m, 1);
        return __builtin_mul_overflow(days, UNIT_NS[3] / UNIT_NS[to], out) ? -1 : 0;
    }
    if (to <= 1) {                                                          /* finer -> Y / M */
        int64_t days;
        if (UNIT_NS[from] >= UNIT_NS[3]) { if (__builtin_mul_overflow(v, UNIT_NS[from] / UNIT_NS[3], &days)) return -1; }
        else days = floordiv(v, UNIT_NS[3] / UNIT_NS[from]);
        int64_t y; int m, d;
        civil_from_days(days, &y, &m, &d);
        *out = to == 0 ? y - 1970 : (y - 1970) * 12 + (m - 1);
        return 0;
    }
    if (UNIT_NS[from] >= UNIT_NS[to]) return __builtin_mul_overflow(v, UNIT_NS[from] / UNIT_NS[to], out) ? -1 : 0;
    *out = floordiv(v, UNIT_NS[to] / UNIT_NS[from]);
    return 0;
}

static int digits(const uint8_t *s, size_t n, size_t *p, int count, int64_t *v) {
    int64_t r = 0;
    for (int k = 0; k < count; k++) { if (*p >= n || s[*p] < '0' || s[*p] > '9') return -1; r = r * 10 + (s[(*p)++] - '0'); }
    *v = r;
    return 0;
}

/* ISO 8601 -> ticks of `unit`. -1: not a date, or a finer part than the unit can hold (so no value can match). "NaT" gives INT64_MIN. */
static int parse_iso(const uint8_t *s, size_t n, int unit, int64_t *out) {
    if (n == 3 && !memcmp(s, "NaT", 3)) { *out = INT64_MIN; return 0; }
    size_t p = 0;
    int64_t y, mo = 1, d = 1, h = 0, mi = 0, sec = 0, frac = 0;
    int finest = 0;                                                         /* 0 Y, 1 M, 3 D, 4 h, 5 m, 6 s, 9 ns */
    if (digits(s, n, &p, 4, &y)) return -1;
    if (p < n && s[p] == '-') { p++; if (digits(s, n, &p, 2, &mo) || mo < 1 || mo > 12) return -1; finest = 1; }
    if (finest == 1 && p < n && s[p] == '-') { p++; if (digits(s, n, &p, 2, &d) || d < 1 || d > 31) return -1; finest = 3; }
    if (finest == 3 && p < n && (s[p] == 'T' || s[p] == ' ')) {
        p++;
        if (digits(s, n, &p, 2, &h) || h > 23) return -1;
        finest = 4;
        if (p < n && s[p] == ':') { p++; if (digits(s, n, &p, 2, &mi) || mi > 59) return -1; finest = 5; }
        if (finest == 5 && p < n && s[p] == ':') { p++; if (digits(s, n, &p, 2, &sec) || sec > 60) return -1; finest = 6; }
        if (finest == 6 && p < n && s[p] == '.') {
            p++;
            int k = 0;
            while (p < n && s[p] >= '0' && s[p] <= '9') { if (k < 9) { frac = frac * 10 + (s[p] - '0'); k++; } else if (s[p] != '0') return -1; p++; }
            if (!k) return -1;
            for (; k < 9; k++) frac *= 10;
            finest = 9;
        }
    }
    if (p != n) return -1;
    int64_t days = days_from_civil(y, (int)mo, (int)d);
    /* the value must be exactly representable in the unit */
    int64_t ns_of_day = (((h * 60 + mi) * 60 + sec) * 1000000000ll) + frac;
    if (unit == 0) { if (mo != 1 || d != 1 || ns_of_day) return -1; *out = y - 1970; return 0; }
    if (unit == 1) { if (d != 1 || ns_of_day) return -1; *out = (y - 1970) * 12 + (mo - 1); return 0; }
    if (unit == 2) { if (ns_of_day || floordiv(days, 7) * 7 != days) return -1; *out = days / 7; return 0; }
    int64_t u = UNIT_NS[unit];
    if (ns_of_day % u) return -1;
    int64_t per_day = UNIT_NS[3] / u, v;
    if (unit == 3) { *out = days; return 0; }
    if (__builtin_mul_overflow(days, per_day, &v) || __builtin_add_overflow(v, ns_of_day / u, out)) return -1;
    (void)finest;
    return 0;
}


/* One condition `column == value` -> up to two physical predicates (validity and value) or, for a text column, the key to look up in the string table
 * (*key, *klen, *tcol). *dead = 1: nothing can match. Shared by the dataset engine and the single-file reader. */
/* One bound of a range on a datetime column, in the column's ticks. 0 ok, 1 nothing can match (NaT), 2 the bound cannot be used. */
static int bound_time(const V9ColInfo *ci, int vt, int64_t i, const uint8_t *s, uint64_t slen, int unit, int64_t *t) {
    if (vt == V9W_TIME) { if (time_convert(i, unit < 0 ? ci->param : unit, ci->param, t)) return 2; }
    else if (vt == V9W_STR) { if (parse_iso(s, slen, ci->param, t)) return 2; }
    else if (vt == V9W_INT) *t = i;
    else return 2;
    return *t == INT64_MIN ? 1 : 0;
}

/* One bound of a range on a scaled-decimal column, as an integer count of 10^-param. 0 ok (*out, *excl), 1 nothing can match, 3 the bound is beyond every value
 * (no bound). A value that is not an exact multiple of the scale falls between two stored values: it becomes the nearest stored value inside the range, inclusive. */
static int bound_scaled(int param, int vt, int64_t i, double d, int excl, int is_hi, int64_t *out, int *excl_out) {
    if (vt != V9W_INT && vt != V9W_FLOAT && vt != V9W_BOOL) return 4;
    double v = vt == V9W_FLOAT ? d : (double)i, p = 1.0;
    if (isnan(v)) return 1;
    for (int j = param; j > 0; j--) p *= 10.0;
    double m = v * p;
    if (!(fabs(m) < 4611686018427387904.0)) return (m > 0) == (is_hi != 0) ? 3 : 1;
    double r = rint(m);
    if (r / p == v) { *out = (int64_t)r; *excl_out = excl; return 0; }
    *out = (int64_t)(is_hi ? floor(m) : ceil(m)); *excl_out = 0;
    return 0;
}

/* A condition value on a decimal64 column (dtype 12) as integer counts of 10^-scale: floor and ceiling (equal when the value is an exact multiple).
 * The value arrives as the text of a decimal.Decimal (V9W_STR), an integer, or a float (its shortest round-trip text, so 0.1 is the decimal 0.1).
 * 0 ok; 1 not a number; the result is clamped by the caller (*huge = +1 / -1 when the value is beyond every int64). */
static int dec_scaled(int scale, int vt, int64_t i, double d, const uint8_t *s, uint64_t slen, __int128 *fl, __int128 *ce, int *huge) {
    typedef unsigned __int128 u128;
    char tmp[40];
    *huge = 0;
    if (vt == V9W_INT || vt == V9W_BOOL) { __int128 v = i; for (int k = 0; k < scale; k++) v *= 10; *fl = *ce = v; return 0; }
    if (vt == V9W_FLOAT) {
        if (isnan(d)) return 1;
        if (isinf(d)) { *huge = d > 0 ? 1 : -1; *fl = *ce = 0; return 0; }
        snprintf(tmp, sizeof tmp, "%.17g", d);
        double back = 0;
        for (int pr = 1; pr <= 17; pr++) { snprintf(tmp, sizeof tmp, "%.*g", pr, d); back = strtod(tmp, NULL); if (back == d) break; }
        s = (const uint8_t *)tmp; slen = strlen(tmp);
    } else if (vt != V9W_STR) return 1;
    uint64_t k = 0;
    int neg = 0;
    if (k < slen && (s[k] == '-' || s[k] == '+')) neg = s[k++] == '-';
    if (k < slen && (s[k] == 'I' || s[k] == 'i')) { *huge = neg ? -1 : 1; *fl = *ce = 0; return 0; }          /* Infinity */
    u128 M = 0;
    int nd = 0, frac = 0, seen_dot = 0, any = 0, dropped = 0, sticky = 0;
    for (; k < slen; k++) {
        if (s[k] == '.') { if (seen_dot) return 1; seen_dot = 1; continue; }
        if (s[k] < '0' || s[k] > '9') break;
        any = 1;
        int dg = s[k] - '0';
        if (M == 0 && dg == 0) { if (seen_dot) frac++; continue; }
        if (nd >= 36) { dropped++; sticky |= dg != 0; if (seen_dot) { /* a dropped fractional digit does not count */ } continue; }
        M = M * 10 + (u128)dg; nd++;
        if (seen_dot) frac++;
    }
    if (!any) return 1;
    long ex = 0;
    if (k < slen && (s[k] == 'e' || s[k] == 'E')) {
        k++;
        int en = 0;
        if (k < slen && (s[k] == '-' || s[k] == '+')) en = s[k++] == '-';
        int ed = 0;
        for (; k < slen && s[k] >= '0' && s[k] <= '9'; k++) { if (ex < 100000) ex = ex * 10 + (s[k] - '0'); ed = 1; }
        if (!ed) return 1;
        if (en) ex = -ex;
    }
    if (k != slen) return 1;
    if (M == 0) { *fl = *ce = 0; return 0; }
    long e10 = ex - frac + dropped + scale;                              /* value * 10^scale = M * 10^e10 */
    if (e10 >= 0) {
        if (e10 + nd > 37) { *huge = neg ? -1 : 1; *fl = *ce = 0; return 0; }
        for (long j = 0; j < e10; j++) M *= 10;
        *fl = *ce = neg ? -(__int128)M : (__int128)M;
        return 0;
    }
    long n = -e10;
    if (n > 38) { *fl = neg ? -1 : 0; *ce = neg ? 0 : 1; return 0; }
    u128 pw = 1;
    for (long j = 0; j < n; j++) pw *= 10;
    u128 q = M / pw, rem = M % pw;
    int inexact = rem != 0 || sticky;
    if (neg) { *fl = -((__int128)q + (inexact ? 1 : 0)); *ce = -(__int128)q; }
    else { *fl = (__int128)q; *ce = (__int128)q + (inexact ? 1 : 0); }
    return 0;
}

/* The range form of v9e_condition. */
static void condition_range(const V9ColInfo *ci, const V9Where *x, V9Pred out[2], uint32_t *nout, V9TextCond *tc, int *dead) {
    int has_lo = (x->op & V9P_LO) != 0, has_hi = (x->op & V9P_HI) != 0;
    int lox = has_lo && (x->op & V9P_LOX), hix = has_hi && (x->op & V9P_HIX);
    if (ci->valid != V9_NO_COL) out[(*nout)++] = (V9Pred){ci->valid, 0, 1, 0.0, 0, 0, 0.0};
    if (!has_lo && !has_hi) { *dead = 2; return; }
    V9Pred pr;
    memset(&pr, 0, sizeof pr);
    pr.col = ci->index; pr.op = V9P_RANGE;
    if (ci->scale >= 0) {                                                 /* decimal64: bounds in the stored integers, rounded inward */
        __int128 lo = 0, hi = 0, fl, ce;
        int hg;
        if (has_lo) {
            if (dec_scaled(ci->scale, x->vt, x->i, x->d, x->s, x->slen, &fl, &ce, &hg)) { *dead = 2; return; }
            if (hg > 0) { *dead = 1; return; }
            if (hg == 0) { lo = lox ? fl + 1 : ce; if (lo > INT64_MAX) { *dead = 1; return; } if (lo < INT64_MIN) lo = INT64_MIN; pr.op |= V9P_LO; pr.i = (int64_t)lo; }
        }
        if (has_hi) {
            if (dec_scaled(ci->scale, x->vt2, x->i2, x->d2, x->s2, x->slen2, &fl, &ce, &hg)) { *dead = 2; return; }
            if (hg < 0) { *dead = 1; return; }
            if (hg == 0) { hi = hix ? ce - 1 : fl; if (hi < INT64_MIN) { *dead = 1; return; } if (hi > INT64_MAX) hi = INT64_MAX; pr.op |= V9P_HI; pr.i2 = (int64_t)hi; }
        }
        if (!(pr.op & (V9P_LO | V9P_HI))) return;
        out[(*nout)++] = pr;
        return;
    }
    switch (ci->kind) {
    case V9_TEXT:
        if ((has_lo && x->vt != V9W_STR) || (has_hi && x->vt2 != V9W_STR)) { *dead = 2; return; }
        tc->has = 1; tc->col = ci->index; tc->key = x->s; tc->klen = x->slen; tc->key2 = x->s2; tc->klen2 = x->slen2; tc->op = x->op;
        return;
    case V9_DATETIME: {
        int64_t lo = INT64_MIN + 1, hi = 0;                           /* a missing lower bound still leaves NaT (the minimum) out */
        int r;
        if (has_lo) { if ((r = bound_time(ci, x->vt, x->i, x->s, x->slen, x->unit, &lo))) { *dead = r; return; } }
        if (has_hi) { if ((r = bound_time(ci, x->vt2, x->i2, x->s2, x->slen2, x->unit2, &hi))) { *dead = r; return; } }
        pr.i = lo; pr.i2 = hi; pr.op |= V9P_LO | (has_hi ? V9P_HI : 0) | (lox ? V9P_LOX : 0) | (hix ? V9P_HIX : 0);
        out[(*nout)++] = pr;
        return;
    }
    case V9_SCALED: {
        int64_t lo = 0, hi = 0; int le = 0, he = 0, r;
        if (has_lo) { r = bound_scaled(ci->param, x->vt, x->i, x->d, lox, 0, &lo, &le); if (r == 4) { *dead = 2; return; } if (r == 1) { *dead = 1; return; } if (r == 0) { pr.op |= V9P_LO | (le ? V9P_LOX : 0); pr.i = lo; } }
        if (has_hi) { r = bound_scaled(ci->param, x->vt2, x->i2, x->d2, hix, 1, &hi, &he); if (r == 4) { *dead = 2; return; } if (r == 1) { *dead = 1; return; } if (r == 0) { pr.op |= V9P_HI | (he ? V9P_HIX : 0); pr.i2 = hi; } }
        if (!(pr.op & (V9P_LO | V9P_HI))) return;
        out[(*nout)++] = pr;
        return;
    }
    case V9_BOOL:
        if ((has_lo && x->vt != V9W_INT && x->vt != V9W_BOOL) || (has_hi && x->vt2 != V9W_INT && x->vt2 != V9W_BOOL)) { *dead = 2; return; }
        if (has_lo) { pr.op |= V9P_LO | (lox ? V9P_LOX : 0); pr.i = x->i; }
        if (has_hi) { pr.op |= V9P_HI | (hix ? V9P_HIX : 0); pr.i2 = x->i2; }
        out[(*nout)++] = pr;
        return;
    default: {
        if ((has_lo && x->vt != V9W_INT && x->vt != V9W_FLOAT && x->vt != V9W_BOOL) || (has_hi && x->vt2 != V9W_INT && x->vt2 != V9W_FLOAT && x->vt2 != V9W_BOOL)) { *dead = 2; return; }
        int isf = (has_lo && x->vt == V9W_FLOAT) || (has_hi && x->vt2 == V9W_FLOAT);
        pr.is_float = isf;
        if (has_lo) { pr.op |= V9P_LO | (lox ? V9P_LOX : 0); pr.i = x->i; pr.d = x->vt == V9W_FLOAT ? x->d : (double)x->i; }
        if (has_hi) { pr.op |= V9P_HI | (hix ? V9P_HIX : 0); pr.i2 = x->i2; pr.d2 = x->vt2 == V9W_FLOAT ? x->d2 : (double)x->i2; }
        out[(*nout)++] = pr;
    }
    }
}

void v9e_condition(const V9ColInfo *ci, const V9Where *x, V9Pred out[2], uint32_t *nout, V9TextCond *tc, int *dead) {
    *nout = 0; *dead = 0; memset(tc, 0, sizeof *tc);
    if (ci->kind == V9_PERM) { *dead = 1; return; }
    if (x->op & V9P_RANGE) { condition_range(ci, x, out, nout, tc, dead); return; }
    if (x->vt == V9W_NEVER) { *dead = 1; return; }
    if (x->vt == V9W_NULL) {
        if (ci->kind == V9_DATETIME) out[(*nout)++] = (V9Pred){ci->index, 0, INT64_MIN, 0.0};
        else if (ci->valid != V9_NO_COL) out[(*nout)++] = (V9Pred){ci->valid, 0, 0, 0.0};
        else *dead = 1;
        return;
    }
    if (ci->valid != V9_NO_COL) out[(*nout)++] = (V9Pred){ci->valid, 0, 1, 0.0};
    if (ci->scale >= 0) {                                                 /* decimal64: an equality needs an exact multiple of the scale */
        __int128 fl, ce;
        int hg;
        if (dec_scaled(ci->scale, x->vt, x->i, x->d, x->s, x->slen, &fl, &ce, &hg) || hg || fl != ce || fl > INT64_MAX || fl < INT64_MIN) { *dead = 1; return; }
        out[(*nout)++] = (V9Pred){ci->index, 0, (int64_t)fl, 0.0};
        return;
    }
    switch (ci->kind) {
    case V9_TEXT:
        if (x->vt != V9W_STR) *dead = 1; else { tc->has = 1; tc->col = ci->index; tc->key = x->s; tc->klen = x->slen; tc->op = 0; }
        break;
    case V9_DATETIME: {
        int64_t t = 0;
        if (x->vt == V9W_TIME) { if (time_convert(x->i, x->unit < 0 ? ci->param : x->unit, ci->param, &t)) { *dead = 1; break; } }
        else if (x->vt == V9W_STR) { if (parse_iso(x->s, x->slen, ci->param, &t)) { *dead = 1; break; } }
        else if (x->vt == V9W_INT) t = x->i;                      /* ticks of the column's own unit */
        else { *dead = 1; break; }
        out[(*nout)++] = (V9Pred){ci->index, 0, t, 0.0};
        break;
    }
    case V9_SCALED: {
        if (x->vt != V9W_INT && x->vt != V9W_FLOAT && x->vt != V9W_BOOL) { *dead = 1; break; }
        double v = x->vt == V9W_FLOAT ? x->d : (double)x->i, p = 1.0;
        for (int j = ci->param; j > 0; j--) p *= 10.0;
        double m = rint(v * p);
        if (!isfinite(m) || fabs(m) >= 4611686018427387904.0 || m / p != v) *dead = 1;
        else out[(*nout)++] = (V9Pred){ci->index, 0, (int64_t)m, 0.0};
        break;
    }
    case V9_BOOL:
        if ((x->vt != V9W_INT && x->vt != V9W_BOOL) || (x->i != 0 && x->i != 1)) *dead = 1;
        else out[(*nout)++] = (V9Pred){ci->index, 0, x->i, 0.0};
        break;
    default: {
        int colf = ci->dtype == 9 || ci->dtype == 10 || ci->dtype == 11;
        if (x->vt == V9W_STR) { *dead = 1; break; }
        int isf = colf || x->vt == V9W_FLOAT;
        if (isf) out[(*nout)++] = (V9Pred){ci->index, 1, 0, x->vt == V9W_FLOAT ? x->d : (double)x->i};
        else out[(*nout)++] = (V9Pred){ci->index, 0, x->i, 0.0};
    }
    }
}


static int query_many_(V9Engine *e, uint32_t nq, const uint32_t *nw, const V9Where *w, uint64_t **rows, uint64_t *counts, char *err, size_t errlen) {
    uint32_t ns = e->man.nseg, tw = 0;
    for (uint32_t q = 0; q < nq; q++) { tw += nw[q]; rows[q] = NULL; counts[q] = 0; }
    V9Pred *base = malloc((2 * (size_t)tw + 1) * sizeof *base);            /* at most a value predicate and a validity predicate per condition */
    V9TextCond *tx = malloc(((size_t)tw + 1) * sizeof *tx);
    uint32_t *bo = calloc((size_t)nq + 1, 4), *to = calloc((size_t)nq + 1, 4);
    uint8_t *dead = calloc((size_t)nq + 1, 1);
    if (!base || !tx || !bo || !to || !dead) { free(base); free(tx); free(bo); free(to); free(dead); return seterr(V9E_ERR, err, errlen, "out of memory"); }
    int rc = 0;
    uint32_t nb = 0, nt = 0, wi = 0;
    for (uint32_t q = 0; q < nq && !rc; q++) {
        bo[q] = nb; to[q] = nt;
        for (uint32_t k = 0; k < nw[q]; k++, wi++) {
            const V9Where *x = &w[wi];
            V9ColInfo ci;
            if (v9e_col_find(e, x->col, x->col_len, &ci)) { rc = seterr(V9E_ERR, err, errlen, "no such column: %.*s", (int)x->col_len, x->col); break; }
            if (dead[q]) continue;
            V9Pred pr[2];
            uint32_t np = 0, tcol = 0;
            V9TextCond tcnd;
            int d = 0;
            (void)tcol;
            v9e_condition(&ci, x, pr, &np, &tcnd, &d);
            if (d == 2) { rc = seterr(V9E_ERR, err, errlen, "a range bound does not fit column %.*s", (int)x->col_len, x->col); break; }
            if (d) { dead[q] = 1; continue; }
            for (uint32_t k2 = 0; k2 < np; k2++) base[nb++] = pr[k2];
            if (tcnd.has) tx[nt++] = tcnd;
        }
    }
    bo[nq] = nb; to[nq] = nt;
    int64_t *found = NULL;
    FindJob *fj = NULL;
    if (!rc && nt && ns) {
        found = malloc((size_t)nt * ns * 16);                       /* two slots per (text condition, segment): the key and, for a range, the upper key */
        fj = calloc((size_t)nt * ns * 2, sizeof *fj);
        if (!found || !fj) rc = seterr(V9E_ERR, err, errlen, "out of memory");
        else {
            for (uint32_t t = 0; t < nt; t++)
                for (uint32_t s = 0; s < ns; s++)
                    for (int k = 0; k < 2; k++) {
                        FindJob *j = &fj[((size_t)t * ns + s) * 2 + k];
                        int range = (tx[t].op & V9P_RANGE) != 0;
                        j->e = e; j->seg = s; j->col = tx[t].col;
                        j->key = k ? tx[t].key2 : tx[t].key; j->klen = k ? tx[t].klen2 : tx[t].klen;
                        if (!range) { j->mode = 0; j->skip = k; }
                        else if (k == 0) { j->mode = (tx[t].op & V9P_LOX) ? 2 : 1; j->skip = !(tx[t].op & V9P_LO); }
                        else { j->mode = (tx[t].op & V9P_HIX) ? 1 : 2; j->skip = !(tx[t].op & V9P_HI); }
                    }
            pool_run(&e->pool, find_task, fj, sizeof *fj, (size_t)nt * ns * 2);
            for (size_t i = 0; i < (size_t)nt * ns * 2; i++) {
                if (fj[i].rc && !rc) rc = seterr(fj[i].rc, err, errlen, "%s", fj[i].err);
                found[i] = fj[i].idx;
            }
        }
    }
    uint32_t *segs = NULL, *np = NULL, *own = NULL;
    V9Pred *pp = NULL;
    uint64_t **jr = NULL, *jc = NULL;
    uint32_t nj = 0;
    if (!rc) {
        size_t cap = (size_t)nq * ns + 1;
        segs = malloc(cap * 4); np = malloc(cap * 4); own = malloc(cap * 4);
        size_t pcap = 0;
        for (uint32_t q = 0; q < nq; q++) pcap += (size_t)ns * ((bo[q + 1] - bo[q]) + (to[q + 1] - to[q]));
        pp = malloc((pcap + 1) * sizeof *pp);
        jr = calloc(cap, sizeof *jr); jc = calloc(cap, 8);
        if (!segs || !np || !own || !pp || !jr || !jc) rc = seterr(V9E_ERR, err, errlen, "out of memory");
    }
    uint32_t npp = 0;
    for (uint32_t q = 0; q < nq && !rc; q++) {
        if (dead[q]) continue;
        if (nw[q] == 0) {                                       /* no condition: every row */
            uint64_t tot = e->base[ns], *all = malloc(tot ? tot * 8 : 1);
            if (!all) { rc = seterr(V9E_ERR, err, errlen, "out of memory"); break; }
            for (uint64_t i = 0; i < tot; i++) all[i] = i;
            rows[q] = all; counts[q] = tot;
            continue;
        }
        for (uint32_t s = 0; s < ns; s++) {
            int skip = 0;
            uint32_t b0 = npp;
            for (uint32_t i = bo[q]; i < bo[q + 1]; i++) pp[npp++] = base[i];
            for (uint32_t t = to[q]; t < to[q + 1] && !skip; t++) {
                int64_t f0 = found[((size_t)t * ns + s) * 2], f1 = found[((size_t)t * ns + s) * 2 + 1];
                if (!(tx[t].op & V9P_RANGE)) {
                    if (f0 < 0) skip = 1; else pp[npp++] = (V9Pred){tx[t].col, 0, f0, 0.0, 0, 0, 0.0};
                } else {                                                   /* the ids f0 .. f1 - 1 of the sorted string table */
                    V9Pred r = {tx[t].col, 0, 0, 0.0, V9P_RANGE, 0, 0.0};
                    if (tx[t].op & V9P_LO) { r.op |= V9P_LO; r.i = f0; }
                    if (tx[t].op & V9P_HI) { r.op |= V9P_HI; r.i2 = f1 - 1; }
                    if ((tx[t].op & V9P_LO) && (tx[t].op & V9P_HI) && f0 > f1 - 1) skip = 1;
                    else if ((tx[t].op & V9P_HI) && f1 == 0) skip = 1;
                    else pp[npp++] = r;
                }
            }
            if (!skip && e->smg[s].ng) {                                 /* conditions on all columns of a merged group become one equality on the segment's own key column */
                uint32_t cnt = npp - b0;
                if (merge_rewrite(&e->smg[s], pp + b0, &cnt) != 0) skip = 1; else npp = b0 + cnt;
            }
            if (skip) { npp = b0; continue; }
            segs[nj] = s; np[nj] = npp - b0; own[nj] = q; nj++;
        }
    }
    if (!rc && nj) rc = fetch_jobs_(e, nj, segs, pp, np, jr, jc, err, errlen);
    if (!rc) {
        for (uint32_t j = 0; j < nj; j++) counts[own[j]] += jc[j];
        for (uint32_t q = 0; q < nq && !rc; q++) {
            if (nw[q] == 0 || dead[q] || !counts[q]) continue;
            rows[q] = malloc(counts[q] * 8);
            if (!rows[q]) rc = seterr(V9E_ERR, err, errlen, "out of memory");
        }
        uint64_t *fill = calloc((size_t)nq + 1, 8);
        if (!fill) rc = rc ? rc : seterr(V9E_ERR, err, errlen, "out of memory");
        for (uint32_t j = 0; j < nj && !rc; j++)
            if (jc[j]) { memcpy(rows[own[j]] + fill[own[j]], jr[j], jc[j] * 8); fill[own[j]] += jc[j]; }
        free(fill);
    }
    for (uint32_t j = 0; j < nj; j++) if (jr) v9_free(jr[j]);
    if (rc) for (uint32_t q = 0; q < nq; q++) { free(rows[q]); rows[q] = NULL; counts[q] = 0; }
    free(segs); free(np); free(own); free(pp); free(jr); free(jc); free(found); free(fj);
    free(base); free(tx); free(bo); free(to); free(dead);
    return rc;
}

/* ---- warm-up: handles, checks, dictionaries, string tables and (up to half the heap) decoded columns, all loaded once at the start ---- */
typedef struct { V9Engine *e; uint32_t seg, w; int verify; V9WarmStats st; int rc; char err[256]; } WarmJob;

static void warm_open_task(void *a, uint32_t wid) {
    (void)wid;
    WarmJob *j = a;
    v9_set_thread_limit(1);
    V9Engine *e = j->e;
    V9File **slot = &e->handles[(size_t)j->seg * e->workers + j->w];
    if (!*slot) {
        *slot = open_seg(e->dir, &e->man.segs[j->seg], j->err, sizeof j->err);
        if (!*slot) { j->rc = V9E_ERR; return; }
    }
    V9File *f = *slot;
    if (j->w > 0) {                                           /* the first handle of the segment has checked every block: the others share its flags */
        V9File *first = e->handles[(size_t)j->seg * e->workers];
        if (first && j->verify) v9_share_checks(f, first);
    }
    if (v9_warm(f, j->w == 0 ? j->verify : 0, &j->st, j->err, sizeof j->err)) { j->rc = V9E_ERR; return; }
    if (j->w == 0 && e->heap) {                               /* string tables go into the heap, shared by all workers */
        for (uint32_t col = 0; col < e->ncols && !j->rc; col++) {
            if (v9_col_kind(f, col) != V9_TEXT) continue;
            HEntry *ent; uint32_t cnt;
            j->rc = seg_text(e, j->seg, col, 0, &ent, &cnt, j->err, sizeof j->err);
            if (!j->rc) heap_release(e->heap, ent);
        }
    }
}

typedef struct { V9Engine *e; uint32_t seg, col; uint64_t bytes; int rc; char err[256]; } WarmCol;

static void warm_col_task(void *a, uint32_t wid) {
    WarmCol *j = a;
    v9_set_thread_limit(1);
    V9Engine *e = j->e;
    V9File *f = handle(e, j->seg, wid, j->err, sizeof j->err);
    if (!f) { j->rc = V9E_ERR; return; }
    uint8_t key[96];
    size_t kl = (size_t)snprintf((char *)key, 80, "%s", SEGID(e->man.segs[j->seg]));
    key[kl++] = 1; key[kl++] = 'C';
    memcpy(key + kl, &j->col, 4); kl += 4;
    ColCtx c = {f, j->col, j->bytes};
    HEntry *ent;
    j->rc = heap_get(e->heap, key, kl, col_load, &c, &ent, j->err, sizeof j->err);
    if (!j->rc) heap_release(e->heap, ent);
}

static int warm_(V9Engine *e, int verify, double fraction, const uint32_t *prefer, uint32_t nprefer, V9EWarm *out, char *err, size_t errlen) {
    V9EWarm w; memset(&w, 0, sizeof w);
    uint32_t ns = e->man.nseg, nw = e->workers;
    int rc = 0;
    for (uint32_t phase = 0; phase < 2 && !rc; phase++) {
        uint32_t per = phase == 0 ? 1 : nw - 1, n = ns * per;
        if (!n) continue;
        WarmJob *jobs = calloc(n, sizeof *jobs);
        if (!jobs) return seterr(V9E_ERR, err, errlen, "out of memory");
        for (uint32_t s = 0; s < ns; s++)
            for (uint32_t k = 0; k < per; k++) { WarmJob *j = &jobs[s * per + k]; j->e = e; j->seg = s; j->w = phase == 0 ? 0 : k + 1; j->verify = verify; }
        pool_run(&e->pool, warm_open_task, jobs, sizeof *jobs, n);
        for (uint32_t i = 0; i < n; i++) {
            if (jobs[i].rc && !rc) rc = seterr(jobs[i].rc, err, errlen, "%s", jobs[i].err);
            w.handles++; w.blocks += jobs[i].st.blocks; w.dicts += jobs[i].st.dicts; w.tables += jobs[i].st.tables;
        }
        free(jobs);
    }
    if (!rc && fraction > 0 && e->heap && ns) {
        /* Which columns: the ones the caller prefers first, then the rest from the smallest up (more columns fit that way), each only if it still fits in
         * `fraction` of the heap. */
        uint64_t room = (uint64_t)((double)e->heap->budget * (fraction > 1 ? 1 : fraction)), used = 0;
        uint32_t nc = e->ncols, *order = malloc(((size_t)nc + 1) * 4);
        uint8_t *taken = calloc((size_t)nc + 1, 1);
        WarmCol *jobs = calloc((size_t)nc * ns + 1, sizeof *jobs);
        if (!order || !taken || !jobs) { free(order); free(taken); free(jobs); return seterr(V9E_ERR, err, errlen, "out of memory"); }
        uint32_t no = 0;
        for (uint32_t i = 0; i < nprefer; i++) if (prefer[i] < nc && !taken[prefer[i]]) { taken[prefer[i]] = 1; order[no++] = prefer[i]; }
        uint32_t rest = no;
        for (uint32_t col = 0; col < nc; col++) if (!taken[col]) order[no++] = col;
        for (uint32_t i = rest; i < no; i++) {                       /* insertion sort of the rest by size; stable, columns are few */
            uint32_t v = order[i];
            uint64_t sz = e->ci[v].itemsize;
            uint32_t k = i;
            while (k > rest && (uint64_t)e->ci[order[k - 1]].itemsize > sz) { order[k] = order[k - 1]; k--; }
            order[k] = v;
        }
        uint32_t n = 0;
        for (uint32_t i = 0; i < no; i++) {
            uint32_t col = order[i];
            if (e->ci[col].kind == V9_PERM) continue;
            uint64_t need = e->base[ns] * (uint64_t)e->ci[col].itemsize;
            if (used + need > room) continue;
            used += need;
            for (uint32_t s = 0; s < ns; s++) { WarmCol *j = &jobs[n++]; j->e = e; j->seg = s; j->col = col; j->bytes = e->man.segs[s].rows * (uint64_t)e->ci[col].itemsize; }
            w.cols++;
        }
        free(order); free(taken);
        pool_run(&e->pool, warm_col_task, jobs, sizeof *jobs, n);
        for (uint32_t i = 0; i < n; i++) {
            if (jobs[i].rc && !rc) rc = seterr(jobs[i].rc, err, errlen, "%s", jobs[i].err);
            else if (!jobs[i].rc) w.bytes += jobs[i].bytes;
        }
        free(jobs);
    }
    if (out) *out = w;
    return rc;
}

static void *verify_main(void *a) {
    V9Engine *e = a;
    char err[200] = {0};
    for (uint32_t s = 0; s < e->man.nseg; s++) {
        V9File *f = open_seg(e->dir, &e->man.segs[s], err, sizeof err);
        int bad = f == NULL;
        if (f) { bad = v9_warm(f, 1, NULL, err, sizeof err) != 0; v9_close(f); }
        if (bad) {
            snprintf(e->verr, sizeof e->verr, "%s: %s", e->man.segs[s].file, err);
            __atomic_store_n(&e->vstate, 2, __ATOMIC_RELEASE);
            return NULL;
        }
    }
    __atomic_store_n(&e->vstate, 1, __ATOMIC_RELEASE);
    return NULL;
}

int v9e_verify_background(V9Engine *e) {
    if (e->vstarted) return 0;
    if (pthread_create(&e->vthread, NULL, verify_main, e) != 0) return -1;
    e->vstarted = 1;
    return 0;
}

int v9e_verify_state(V9Engine *e, char *msg, size_t n) {
    int s = __atomic_load_n(&e->vstate, __ATOMIC_ACQUIRE);
    if (s == 2 && msg && n) snprintf(msg, n, "%s", e->verr);
    return s;
}

/* Queries run under the read side of warm_lock; v9e_warm takes the write side, so a warm-up never overlaps a query on the same engine. */
int v9e_fetch(V9Engine *e, const V9Pred *preds, uint32_t n, uint64_t **rows, uint64_t *count, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = fetch_(e, preds, n, rows, count, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_fetch_jobs(V9Engine *e, uint32_t nj, const uint32_t *segs, const V9Pred *preds, const uint32_t *npreds, uint64_t **rows, uint64_t *counts, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = fetch_jobs_(e, nj, segs, preds, npreds, rows, counts, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_take(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = take_(e, col, rows, n, out, out_bytes, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_read_column(V9Engine *e, uint32_t col, void *out, uint64_t out_bytes, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = read_column_(e, col, out, out_bytes, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_text_find(V9Engine *e, uint32_t col, const uint8_t *key, uint64_t klen, int64_t *idx, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = text_find_(e, col, key, klen, idx, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_take_text(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, uint64_t **offsets, uint8_t **data, uint64_t *data_len, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = take_text_(e, col, rows, n, offsets, data, data_len, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_logical(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, uint8_t *mask, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = logical_(e, col, rows, n, out, out_bytes, mask, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_query_many(V9Engine *e, uint32_t nq, const uint32_t *nw, const V9Where *w, uint64_t **rows, uint64_t *counts, char *err, size_t errlen) {
    pthread_rwlock_rdlock(&e->warm_lock);
    int rc = query_many_(e, nq, nw, w, rows, counts, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}

int v9e_warm(V9Engine *e, int verify, double fraction, const uint32_t *prefer, uint32_t nprefer, V9EWarm *out, char *err, size_t errlen) {
    pthread_rwlock_wrlock(&e->warm_lock);
    int rc = warm_(e, verify, fraction, prefer, nprefer, out, err, errlen);
    pthread_rwlock_unlock(&e->warm_lock);
    return rc;
}
