/* leak.c */
#include "leak.h"
#ifdef VCOL_LOG_LEAKS
#define VLOG_SHARDS 64
typedef struct VlogPiece { struct VlogPiece *next; void *p; size_t n; const char *file; uint32_t line; } VlogPiece;
/* pieces are found by address. Shard and place in it come from different bits of the hash */
static struct { pthread_mutex_t lock; VlogPiece **t; size_t size, n; } vlog_shard[VLOG_SHARDS];
static pthread_once_t vlog_shard_once = PTHREAD_ONCE_INIT;
static uint64_t vlog_leak_bytes;
static void vlog_shard_init(void) { for (int k = 0; k < VLOG_SHARDS; k++) pthread_mutex_init(&vlog_shard[k].lock, NULL); }
static uint64_t vlog_piece_hash(const void *p) { uint64_t x = (uint64_t)(uintptr_t)p >> 4; x *= 0x9E3779B97F4A7C15ull; return x ^ x >> 32; }

static void vlog_piece_add(void *p, size_t n, const char *file, uint32_t line) {
    VlogPiece *x = (VlogPiece *)malloc(sizeof *x);
    if (!x) return;                                                    /* not counted, but the program goes on */
    uint64_t h = vlog_piece_hash(p);
    pthread_once(&vlog_shard_once, vlog_shard_init);
    __typeof__(vlog_shard[0]) *s = &vlog_shard[h % VLOG_SHARDS];
    *x = (VlogPiece){NULL, p, n, file, line};
    pthread_mutex_lock(&s->lock);
    if (s->n >= s->size) {
        size_t size = s->size ? s->size * 2 : 256;
        VlogPiece **t = (VlogPiece **)calloc(size, sizeof *t);
        if (t) {
            for (size_t k = 0; k < s->size; k++) for (VlogPiece *q = s->t[k], *next; q; q = next) { next = q->next; size_t at = (vlog_piece_hash(q->p) >> 6) & (size - 1); q->next = t[at]; t[at] = q; }
            free(s->t); s->t = t; s->size = size;
        } else if (!s->size) { pthread_mutex_unlock(&s->lock); free(x); return; }
    }
    size_t at = (h >> 6) & (s->size - 1), old = 0;
    VlogPiece *same = s->t[at];
    while (same && same->p != p) same = same->next;
    if (same) { old = same->n; same->n = n; same->file = file; same->line = line; }      /* somebody gave the old one back with plain free */
    else { x->next = s->t[at]; s->t[at] = x; s->n++; }
    pthread_mutex_unlock(&s->lock);
    if (same) { free(x); __atomic_fetch_sub(&vlog_leak_bytes, old, __ATOMIC_RELAXED); }
    __atomic_fetch_add(&vlog_leak_bytes, n, __ATOMIC_RELAXED);
}
static int vlog_piece_take(const void *p, VlogPiece *was) {
    uint64_t h = vlog_piece_hash(p);
    VlogPiece *x = NULL;
    pthread_once(&vlog_shard_once, vlog_shard_init);
    __typeof__(vlog_shard[0]) *s = &vlog_shard[h % VLOG_SHARDS];
    pthread_mutex_lock(&s->lock);
    if (s->size) for (VlogPiece **q = &s->t[(h >> 6) & (s->size - 1)]; *q; q = &(*q)->next) if ((*q)->p == p) { x = *q; *q = x->next; s->n--; break; }
    pthread_mutex_unlock(&s->lock);
    if (!x) return 0;
    __atomic_fetch_sub(&vlog_leak_bytes, x->n, __ATOMIC_RELAXED);
    *was = *x;
    free(x);
    return 1;
}
void *vcol_leak_malloc(size_t n, const char *file, uint32_t line) { void *p = malloc(n); if (p) vlog_piece_add(p, n, file, line); return p; }
void *vcol_leak_calloc(size_t n, size_t each, const char *file, uint32_t line) { void *p = calloc(n, each); if (p) vlog_piece_add(p, n * each, file, line); return p; }
char *vcol_leak_strdup(const char *s, const char *file, uint32_t line) { char *p = v9_strdup(s); if (p) vlog_piece_add(p, strlen(p) + 1, file, line); return p; }
/* taken out before the memory goes back: from then on another thread can get the same address */
void vcol_leak_free(void *p) { VlogPiece was; if (p) vlog_piece_take(p, &was); free(p); }
void *vcol_leak_realloc(void *p, size_t n, const char *file, uint32_t line) {
    VlogPiece was;
    if (!n) n = 1;                                                     /* 0 means different things in different C libraries */
    int had = p && vlog_piece_take(p, &was);
    void *q = realloc(p, n);
    if (q) vlog_piece_add(q, n, file, line);
    else if (had) vlog_piece_add(was.p, was.n, was.file, was.line);
    return q;
}
uint64_t vcol_leaks_bytes(void) { return __atomic_load_n(&vlog_leak_bytes, __ATOMIC_RELAXED); }

typedef struct { const char *file; uint32_t line; uint64_t count, bytes; } VlogLeakAt;
static int vlog_leak_place(const void *a, const void *b) {
    const VlogLeakAt *x = (const VlogLeakAt *)a, *y = (const VlogLeakAt *)b;
    int c = strcmp(x->file, y->file);
    return c ? c : x->line < y->line ? -1 : x->line > y->line;
}
static int vlog_leak_most(const void *a, const void *b) { const VlogLeakAt *x = (const VlogLeakAt *)a, *y = (const VlogLeakAt *)b; return x->bytes < y->bytes ? 1 : x->bytes > y->bytes ? -1 : vlog_leak_place(a, b); }
int vcol_leaks_report(WJBuf *o) {
    VlogLeakAt *l = NULL;
    size_t n = 0, cap = 0, m = 0;
    pthread_once(&vlog_shard_once, vlog_shard_init);
    for (int k = 0; k < VLOG_SHARDS; k++) {
        pthread_mutex_lock(&vlog_shard[k].lock);
        if (cap - n < vlog_shard[k].n) {
            size_t c = (n + vlog_shard[k].n) * 2;
            VlogLeakAt *q = (VlogLeakAt *)realloc(l, c * sizeof *q);
            if (!q) { pthread_mutex_unlock(&vlog_shard[k].lock); free(l); return VU_E_OTHER; }
            l = q; cap = c;
        }
        for (size_t t = 0; t < vlog_shard[k].size; t++) for (const VlogPiece *x = vlog_shard[k].t[t]; x; x = x->next) l[n++] = (VlogLeakAt){x->file ? x->file : "?", x->line, 1, x->n};
        pthread_mutex_unlock(&vlog_shard[k].lock);
    }
    if (n) qsort(l, n, sizeof *l, vlog_leak_place);
    for (size_t k = 0; k < n; k++) {
        if (m && !vlog_leak_place(&l[m - 1], &l[k])) { l[m - 1].count++; l[m - 1].bytes += l[k].bytes; } else l[m++] = l[k];
    }
    if (m) qsort(l, m, sizeof *l, vlog_leak_most);
    wjb_put(o, "[", 1);
    for (size_t k = 0; k < m; k++) {
        char t[256];
        const char *b = l[k].file;
        for (const char *p = b; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
        int w = snprintf(t, sizeof t, "%s{\"at\":\"%.100s:%u\",\"count\":%llu,\"bytes\":%llu}", k ? "," : "", b, (unsigned)l[k].line, (unsigned long long)l[k].count, (unsigned long long)l[k].bytes);
        wjb_put(o, t, (uint64_t)w);
    }
    wjb_put(o, "]", 1);
    free(l);
    return 0;
}
#undef VLOG_SHARDS
#endif
