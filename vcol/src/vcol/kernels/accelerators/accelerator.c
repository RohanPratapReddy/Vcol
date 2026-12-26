/* kernels/accelerators/accelerator.c: Intel QAT through its plugin for zstd (github.com/intel/QAT-ZSTD-Plugin, 1.0). Part of vcol.c.
 *
 * The plugin is a library of its own, opened when a write asks for the device: Vcol neither links it nor brings it along. zstd gives it blocks of up to 128 KiB and gets back where
 * each repetition is; zstd writes the frame. A block that the device refuses is searched by zstd itself. A device or a plugin with a fault could make a frame that unpacks to
 * something else, so every frame is unpacked and compared before it counts; the first wrong one ends the use of the device for this process.
 * No machine with QAT was at hand yet: until it ran on one, VCOL_UNTESTED=qat has to say that it may be used. */
#if defined(__linux__) && ZSTD_VERSION_NUMBER >= 10504
/* in zstd.h only for programs that link zstd statically; weak: a libzstd without it is one without the device */
extern void ZSTD_registerSequenceProducer(ZSTD_CCtx *c, void *state, size_t (*producer)(void *, void *, size_t, const void *, size_t, const void *, size_t, int, size_t)) __attribute__((weak));
#define AC_VALIDATE ((ZSTD_cParameter)1009)                /* ZSTD_c_validateSequences */
#define AC_FALLBACK ((ZSTD_cParameter)1014)                /* ZSTD_c_enableSeqProducerFallback */

typedef size_t (*AcProducer)(void *state, void *seqs, size_t cap, const void *src, size_t n, const void *dict, size_t nd, int level, size_t window);
typedef struct AcOne { struct AcOne *next; ZSTD_CCtx *c; ZSTD_DCtx *d; void *state; } AcOne;      /* what one thread needs; kept for the next chunk */
static struct { int (*start)(void); void *(*state)(void); void (*unstate)(void *); AcProducer find; int up; pid_t pid; char why[200]; uint64_t made, refused, wrong; } ac;
static pthread_once_t ac_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t ac_mu = PTHREAD_MUTEX_INITIALIZER;
static AcOne *ac_free;

static size_t ac_find(void *state, void *seqs, size_t cap, const void *src, size_t n, const void *dict, size_t nd, int level, size_t window) {
    const size_t k = ac.find(state, seqs, cap, src, n, dict, nd, level, window);
    if (k > cap || (!k && n)) { __atomic_add_fetch(&ac.refused, 1, __ATOMIC_RELAXED); return (size_t)-1; }
    return k;
}
static void ac_open(void) {
    const char *may = getenv("VCOL_UNTESTED"), *pin = getenv("VCOL_QAT_LIBRARY");
    if (!may || !strstr(may, "qat")) { snprintf(ac.why, sizeof ac.why, "Intel QAT has not been tested on a real device yet; VCOL_UNTESTED=qat uses it all the same"); return; }
    if (!ZSTD_registerSequenceProducer) { snprintf(ac.why, sizeof ac.why, "this libzstd takes no help from a device"); return; }
    void *h = v9_dlopen(pin && *pin ? pin : "libqatseqprod.so.1");
    if (!h && !(pin && *pin)) h = v9_dlopen("libqatseqprod.so");
    if (!h) { snprintf(ac.why, sizeof ac.why, "the QAT plugin for zstd (libqatseqprod.so) cannot be opened"); return; }
#define AC_GET(field, symbol) do { void *f = v9_dlsym(h, symbol); memcpy(&ac.field, &f, sizeof f); } while (0)
    AC_GET(start, "QZSTD_startQatDevice"); AC_GET(state, "QZSTD_createSeqProdState"); AC_GET(unstate, "QZSTD_freeSeqProdState"); AC_GET(find, "qatSequenceProducer");
#undef AC_GET
    if (!ac.start || !ac.state || !ac.unstate || !ac.find) { snprintf(ac.why, sizeof ac.why, "the QAT plugin for zstd does not have the functions that are needed"); return; }
    const int rc = ac.start();
    if (rc) { snprintf(ac.why, sizeof ac.why, "the QAT device does not start (%d): %s", rc, rc == -2 ? "it cannot do what zstd needs" : "is its driver running, with a section for this process?"); return; }
    ac.pid = getpid(); __atomic_store_n(&ac.up, 1, __ATOMIC_RELEASE);
}
int accel_start(char *err, size_t errlen) {
    pthread_once(&ac_once, ac_open);
    if (__atomic_load_n(&ac.up, __ATOMIC_ACQUIRE) && ac.pid == getpid()) return 0;
    if (err && errlen) snprintf(err, errlen, "%s", ac.why[0] ? ac.why : __atomic_load_n(&ac.wrong, __ATOMIC_RELAXED) ? "the QAT device gave a wrong answer and is not used any more" : "the QAT device belongs to the process that this one was forked from");
    return -1;
}
static void ac_drop(AcOne *o) { if (!o) return; ZSTD_freeCCtx(o->c); ZSTD_freeDCtx(o->d); if (o->state) ac.unstate(o->state); free(o); }
static AcOne *ac_take(void) {
    pthread_mutex_lock(&ac_mu);
    AcOne *o = ac_free;
    if (o) ac_free = o->next;
    pthread_mutex_unlock(&ac_mu);
    if (o) return o;
    if (!(o = (AcOne *)calloc(1, sizeof *o))) return NULL;
    o->c = ZSTD_createCCtx(); o->d = ZSTD_createDCtx(); o->state = ac.state();
    if (!o->c || !o->d || !o->state) { ac_drop(o); return NULL; }
    ZSTD_registerSequenceProducer(o->c, o->state, ac_find);
    if (ZSTD_isError(ZSTD_CCtx_setParameter(o->c, AC_FALLBACK, 1)) || ZSTD_isError(ZSTD_CCtx_setParameter(o->c, AC_VALIDATE, 1))) { ac_drop(o); return NULL; }
    return o;
}
static void ac_give(AcOne *o) { pthread_mutex_lock(&ac_mu); o->next = ac_free; ac_free = o; pthread_mutex_unlock(&ac_mu); }
int64_t accel_zstd(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level) {
    if (n < ACCEL_LEAST || level < 1 || level > 12 || accel_start(NULL, 0)) return -1;      /* the device knows levels 1 to 12 */
    AcOne *o = ac_take();
    uint8_t *back = o ? (uint8_t *)malloc(n) : NULL;
    if (!back) { ac_drop(o); return -1; }
    int64_t got = -1;
    if (!ZSTD_isError(ZSTD_CCtx_setParameter(o->c, ZSTD_c_compressionLevel, level))) {
        const size_t k = ZSTD_compress2(o->c, dst, cap, src, n);
        if (!ZSTD_isError(k)) {
            if (ZSTD_decompressDCtx(o->d, back, n, dst, k) == n && !memcmp(back, src, n)) got = (int64_t)k;
            else { __atomic_add_fetch(&ac.wrong, 1, __ATOMIC_RELAXED); __atomic_store_n(&ac.up, 0, __ATOMIC_RELEASE); }
        }
    }
    free(back);
    if (got < 0) ac_drop(o); else { __atomic_add_fetch(&ac.made, 1, __ATOMIC_RELAXED); ac_give(o); }
    return got;
}
void accel_counts(uint64_t n[3]) { n[0] = __atomic_load_n(&ac.made, __ATOMIC_RELAXED); n[1] = __atomic_load_n(&ac.refused, __ATOMIC_RELAXED); n[2] = __atomic_load_n(&ac.wrong, __ATOMIC_RELAXED); }
#else
int accel_start(char *err, size_t errlen) { if (err && errlen) snprintf(err, errlen, "Intel QAT is used on Linux only, with zstd 1.5.4 or newer"); return -1; }
int64_t accel_zstd(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level) { (void)dst; (void)cap; (void)src; (void)n; (void)level; return -1; }
void accel_counts(uint64_t n[3]) { n[0] = n[1] = n[2] = 0; }
#endif
