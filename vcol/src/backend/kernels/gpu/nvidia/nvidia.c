/* kernels/gpu/nvidia/nvidia.c: the driver of an NVIDIA card, opened when somebody asks for it. Part of vcol.c, which is not linked to it and needs no toolkit.
 *
 * - The context is the one that the caller's memory belongs to. Vcol makes none, and starts no card by itself.
 * - Everything goes through the default stream of that context, in order: after what the caller has put there, and before what comes next. Streams made without
 *   CU_STREAM_NON_BLOCKING wait for it as well.
 * - The kernel is loaded once per context and stays until the caller ends that context. Contexts are told apart by their number, which is never used twice; an old driver
 *   does not give one, and there the kernel is loaded anew for every call. */
#ifdef _WIN32
#define NV_CALL __stdcall
#else
#define NV_CALL
#endif
typedef int (NV_CALL *NvFn)(void);
static struct {
    int ok;
    int (NV_CALL *pointer)(void *, int, uint64_t);
    int (NV_CALL *range)(uint64_t *, size_t *, uint64_t);
    int (NV_CALL *push)(void *);
    int (NV_CALL *pop)(void **);
    int (NV_CALL *number)(void *, unsigned long long *);
    int (NV_CALL *load)(void **, const void *);
    int (NV_CALL *unload)(void *);
    int (NV_CALL *function)(void **, void *, const char *);
    int (NV_CALL *up)(uint64_t, const void *, size_t);
    int (NV_CALL *launch)(void *, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, void *, void **, void **);
    int (NV_CALL *wait)(void *);
    int (NV_CALL *name)(int, const char **);
} nv;
static pthread_once_t nv_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t nv_lock = PTHREAD_MUTEX_INITIALIZER;
enum { NV_CONTEXTS = 16 };
static struct { unsigned long long number; void *module, *cells; } nv_loaded[NV_CONTEXTS];
static uint32_t nv_nloaded;

static void nv_find(void) {
#ifdef _WIN32
    void *h = (void *)LoadLibraryExA("nvcuda.dll", NULL, 0x800);      /* LOAD_LIBRARY_SEARCH_SYSTEM32: where drivers are, and nowhere else */
#elif defined(__linux__)
    void *h = v9_dlopen("libcuda.so.1");
    if (!h) h = v9_dlopen("/usr/lib/wsl/lib/libcuda.so.1");
#else
    void *h = NULL;
#endif
    if (!h) return;
#define NV_GET(field, symbol) do { NvFn fn = (NvFn)v9_dlsym(h, symbol); memcpy(&nv.field, &fn, sizeof fn); } while (0)
    NV_GET(pointer, "cuPointerGetAttribute"); NV_GET(range, "cuMemGetAddressRange_v2"); NV_GET(push, "cuCtxPushCurrent_v2"); NV_GET(pop, "cuCtxPopCurrent_v2");
    NV_GET(number, "cuCtxGetId"); NV_GET(load, "cuModuleLoadData"); NV_GET(unload, "cuModuleUnload"); NV_GET(function, "cuModuleGetFunction");
    NV_GET(up, "cuMemcpyHtoD_v2"); NV_GET(launch, "cuLaunchKernel"); NV_GET(wait, "cuStreamSynchronize"); NV_GET(name, "cuGetErrorName");
#undef NV_GET
    nv.ok = nv.pointer && nv.range && nv.push && nv.pop && nv.load && nv.unload && nv.function && nv.up && nv.launch && nv.wait;
}
static int nv_fail(const char *what, int code, char *err, size_t errlen) {
    const char *s = NULL;
    if (nv.name && nv.name(code, &s)) s = NULL;
    if (err && errlen) snprintf(err, errlen, "the graphics card: %s: %s (%d)", what, s ? s : "error", code);
    return -1;
}
static int nv_say(const char *what, char *err, size_t errlen) { if (err && errlen) snprintf(err, errlen, "%s", what); return -1; }

/* the kernel in the current context */
static int nv_kernel(NvCard *c, char *err, size_t errlen) {
    unsigned long long number = 0;
    const int known = nv.number && !nv.number(c->context, &number);
    int rc = 0;
    pthread_mutex_lock(&nv_lock);
    for (uint32_t k = 0; known && k < nv_nloaded; k++) if (nv_loaded[k].number == number) { c->module = nv_loaded[k].module; c->cells = nv_loaded[k].cells; c->keep = 1; }
    if (!c->cells) {
        size_t n = 1, at = 0;
        const size_t lines = sizeof cells_ptx / sizeof cells_ptx[0];
        for (size_t k = 0; k < lines; k++) n += strlen(cells_ptx[k]);
        char *t = (char *)malloc(n);
        if (!t) rc = nv_say("out of memory", err, errlen);
        else {
            for (size_t k = 0; k < lines; k++) { const size_t l = strlen(cells_ptx[k]); memcpy(t + at, cells_ptx[k], l); at += l; }
            t[at] = 0;
            int e = nv.load(&c->module, t);
            if (e) { c->module = NULL; rc = nv_fail("the kernel cannot be loaded", e, err, errlen); }
            else if ((e = nv.function(&c->cells, c->module, "vcol_cells"))) { nv.unload(c->module); c->module = c->cells = NULL; rc = nv_fail("the kernel cannot be found", e, err, errlen); }
            else if (known && nv_nloaded < NV_CONTEXTS) { nv_loaded[nv_nloaded].number = number; nv_loaded[nv_nloaded].module = c->module; nv_loaded[nv_nloaded++].cells = c->cells; c->keep = 1; }
            free(t);
        }
    }
    pthread_mutex_unlock(&nv_lock);
    return rc;
}
static int nv_open(NvCard *c, const uint64_t *at, const uint64_t *size, int n, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    pthread_once(&nv_once, nv_find);
    if (!nv.ok) return nv_say("no driver of an NVIDIA card was found", err, errlen);
    for (int k = 0; k < n; k++) {
        if (!size[k]) continue;
        unsigned type = 0; void *context = NULL; uint64_t base = 0; size_t have = 0;
        if (size[k] > UINT64_MAX - at[k] || nv.pointer(&type, 2, at[k]) || type != 2) return nv_say("an address is not in the memory of a graphics card", err, errlen);      /* MEMORY_TYPE: DEVICE */
        if (nv.pointer(&context, 1, at[k]) || !context) return nv_say("the memory of the graphics card belongs to no context", err, errlen);
        if (c->context && context != c->context) return nv_say("the addresses belong to different contexts of the graphics card", err, errlen);
        c->context = context;
        int e = nv.push(context);
        if (e) return nv_fail("its context cannot be used", e, err, errlen);
        e = nv.range(&base, &have, at[k]);
        nv.pop(&context);
        if (e) return nv_fail("the size of the memory is not known", e, err, errlen);
        if (at[k] < base || at[k] - base > have || size[k] > have - (at[k] - base)) return nv_say("the memory of the graphics card ends too early", err, errlen);
    }
    if (!c->context) return nv_say("no memory of a graphics card was given", err, errlen);
    return 0;
}
static int nv_in(const NvCard *c, char *err, size_t errlen) { const int e = nv.push(c->context); return e ? nv_fail("its context cannot be used", e, err, errlen) : 0; }
static void nv_out(void) { void *was; nv.pop(&was); }
static void nv_close(NvCard *c) {
    if (c->module && !c->keep && !nv_in(c, NULL, 0)) { nv.unload(c->module); nv_out(); }
    memset(c, 0, sizeof *c);
}
static int nv_ready(NvCard *c, char *err, size_t errlen) {
    if (nv_in(c, err, errlen)) return -1;
    const int rc = nv_kernel(c, err, errlen);
    nv_out();
    return rc;
}
static int nv_up(const NvCard *c, uint64_t to, const void *from, uint64_t n, char *err, size_t errlen) {
    if (!n) return 0;
    if (nv_in(c, err, errlen)) return -1;
    const int e = nv.up(to, from, (size_t)n);
    nv_out();
    return e ? nv_fail("a copy failed", e, err, errlen) : 0;
}
static int nv_cells(const NvCard *c, uint64_t cells, uint64_t which, uint32_t groups, char *err, size_t errlen) {
    void *args[2] = {&cells, &which};
    if (nv_in(c, err, errlen)) return -1;
    const int e = nv.launch(c->cells, groups, 1, 1, CELL_GROUP, 1, 1, 0, NULL, args, NULL);
    nv_out();
    return e ? nv_fail("the kernel cannot be started", e, err, errlen) : 0;
}
static int nv_wait(const NvCard *c, char *err, size_t errlen) {
    if (nv_in(c, err, errlen)) return -1;
    const int e = nv.wait(NULL);
    nv_out();
    return e ? nv_fail("the work was not finished", e, err, errlen) : 0;
}
