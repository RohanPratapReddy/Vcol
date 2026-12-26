/* usage.c: how busy this computer is: processors, memory, graphics cards. Part of vcol.c; workers.c asks four times a second at most, and only while tasks come or wait.
 * What cannot be measured counts as free. One caller at a time (wk.looking). */

typedef struct { double at, own; uint64_t all, idle; } WkClock;
static WkClock wk_clock;
static double wk_own_cpus = -1;                                      /* so many processors this process kept busy lately; -1: not known yet */

#ifdef _WIN32
static double wk_own_time(void) {
    FILETIME a, b, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u)) return 0;
    return ((double)((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + (double)((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e7;
}
static int wk_all_time(uint64_t *all, uint64_t *idle) {
    FILETIME i, k, u;
    if (!GetSystemTimes(&i, &k, &u)) return 0;
    *idle = (uint64_t)i.dwHighDateTime << 32 | i.dwLowDateTime;
    *all = ((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime);      /* the time of the kernel has the idle time in it */
    return 1;
}
#else
static double wk_own_time(void) { struct timespec t; return clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) ? 0 : (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static int wk_all_time(uint64_t *all, uint64_t *idle) {
#ifdef __linux__
    unsigned long long v[8] = {0};
    char line[256];
    FILE *f = fopen("/proc/stat", "re");
    if (!f) return 0;
    const int n = fgets(line, sizeof line, f) ? sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) : 0;
    fclose(f);
    if (n < 4) return 0;
    *all = 0;
    for (int k = 0; k < 8; k++) *all += v[k];
    *idle = v[3] + v[4];
    return 1;
#else
    (void)all; (void)idle;
    return 0;
#endif
}
#endif
/* how many processors this process may keep busy now: those that others do not use, at least a quarter of `most`, at most all of it */
static int wk_free_cpus(int most) {
    const double n = (double)v9_ncpus();
    double others = -1;
    WkClock c = {mono_now(), wk_own_time(), 0, 0};
    if (wk_clock.at > 0 && c.at > wk_clock.at) wk_own_cpus = (c.own - wk_clock.own) / (c.at - wk_clock.at);
    if (wk_all_time(&c.all, &c.idle)) {
        if (wk_clock.all && c.all > wk_clock.all && c.at > wk_clock.at) {
            const double idle = c.idle > wk_clock.idle ? (double)(c.idle - wk_clock.idle) : 0;
            others = n * (1 - idle / (double)(c.all - wk_clock.all)) - (c.own - wk_clock.own) / (c.at - wk_clock.at);
        }
    }
#if !defined(_WIN32) && !defined(__linux__) && !defined(__ANDROID__)
    else {                                                           /* the mean of the last minute, this process included: how much of it is ours is taken from its own clock */
        double load = 0;
        if (getloadavg(&load, 1) == 1 && wk_clock.at > 0 && c.at > wk_clock.at) others = load - (c.own - wk_clock.own) / (c.at - wk_clock.at);
    }
#endif
    wk_clock = c;
    if (others < 0) return most;
    const int free_now = (int)(n - others + 0.5), least = most > 4 ? most / 4 : 1;
    return free_now < least ? least : free_now > most ? most : free_now;
}

/* ---- graphics cards. NVIDIA: its library. Linux: files of the drivers of AMD, Intel, Adreno, Mali, Jetson. Windows: the counters of the system. macOS: IOKit. Where nobody says it,
 * workers.c finds out by itself how many tasks at once are fastest (wk_card_try) */
typedef struct { unsigned gpu, memory; } WkNvUse;
static struct { int asked, ok; unsigned n; int (NV_CALL *use)(void *, WkNvUse *); void *card[16]; } wk_nv;
static void wk_nv_find(void) {
    wk_nv.asked = 1;
#ifdef _WIN32
    void *h = (void *)LoadLibraryExA("nvml.dll", NULL, 0x800);
#elif defined(__linux__)
    void *h = v9_dlopen("libnvidia-ml.so.1");
    if (!h) h = v9_dlopen("/usr/lib/wsl/lib/libnvidia-ml.so.1");
#else
    void *h = NULL;
#endif
    if (!h) return;
    int (NV_CALL *init)(void), (NV_CALL *count)(unsigned *), (NV_CALL *get)(unsigned, void **);
    NvFn fn;
    fn = (NvFn)v9_dlsym(h, "nvmlInit_v2"); memcpy(&init, &fn, sizeof fn);
    fn = (NvFn)v9_dlsym(h, "nvmlDeviceGetCount_v2"); memcpy(&count, &fn, sizeof fn);
    fn = (NvFn)v9_dlsym(h, "nvmlDeviceGetHandleByIndex_v2"); memcpy(&get, &fn, sizeof fn);
    fn = (NvFn)v9_dlsym(h, "nvmlDeviceGetUtilizationRates"); memcpy(&wk_nv.use, &fn, sizeof fn);
    if (!init || !count || !get || !wk_nv.use || init() || count(&wk_nv.n)) return;
    if (wk_nv.n > 16) wk_nv.n = 16;
    for (unsigned k = 0; k < wk_nv.n; k++) if (get(k, &wk_nv.card[k])) wk_nv.card[k] = NULL;
    wk_nv.ok = 1;
}
#ifdef __linux__
#include <dirent.h>
static int wk_file_number(const char *path, unsigned long long *v) {
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    const int ok = fscanf(f, "%llu", v) == 1;
    fclose(f);
    return ok;
}
/* a card that counts the milliseconds in which it did nothing. -1: not known, or asked for the first time */
static int wk_idle_use(int place, const char *path) {
    static struct { double at; unsigned long long ms; } was[32];
    unsigned long long ms = 0;
    if (!wk_file_number(path, &ms) || !ms) return -1;
    const double now = mono_now(), t = (now - was[place].at) * 1000, idle = (double)(ms - was[place].ms);
    const int known = was[place].at > 0 && ms >= was[place].ms && t > 50;
    was[place].at = now; was[place].ms = ms;
    return !known ? -1 : idle >= t ? 0 : (int)(100 * (1 - idle / t));
}
static int wk_card_system(void) {
    int most = -1;
    char p[320];
    unsigned long long v;
#define WK_MOST(x) do { const int x_ = (x); if (x_ > most) most = x_; } while (0)
    for (int k = 0; k < 8; k++) {
        snprintf(p, sizeof p, "/sys/class/drm/card%d/device/gpu_busy_percent", k);
        if (wk_file_number(p, &v)) { WK_MOST((int)v); continue; }
        for (int g = 0; g < 2; g++) {                                /* Intel: i915, xe */
            snprintf(p, sizeof p, "/sys/class/drm/card%d/gt/gt%d/rc6_residency_ms", k, g); WK_MOST(wk_idle_use(4 * k + g, p));
            snprintf(p, sizeof p, "/sys/class/drm/card%d/device/tile0/gt%d/gtidle/idle_residency_ms", k, g); WK_MOST(wk_idle_use(4 * k + 2 + g, p));
        }
    }
    if (wk_file_number("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", &v)) WK_MOST((int)v);
    if (wk_file_number("/sys/devices/platform/gpu.0/load", &v) || wk_file_number("/sys/devices/gpu.0/load", &v)) WK_MOST((int)(v / 10));      /* of a thousand */
    DIR *d = opendir("/sys/class/devfreq");
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strstr(e->d_name, "gpu") && !strstr(e->d_name, "mali")) continue;
        snprintf(p, sizeof p, "/sys/class/devfreq/%.200s/load", e->d_name);
        if (wk_file_number(p, &v)) WK_MOST((int)v);                  /* 38@800000000Hz */
    }
    if (d) closedir(d);
#undef WK_MOST
    return most;
}
#elif defined(_WIN32)
#include <pdh.h>
/* as the task manager: what all programs together use of an engine of a card; the busiest engine counts */
static int wk_card_system(void) {
    static struct {
        int asked; void *query, *counter;
        LONG (WINAPI *collect)(void *);
        LONG (WINAPI *get)(void *, DWORD, DWORD *, DWORD *, PDH_FMT_COUNTERVALUE_ITEM_A *);
    } q;
    if (!q.asked) {
        q.asked = 1;
        HMODULE h = LoadLibraryExA("pdh.dll", NULL, 0x800);
        LONG (WINAPI *open)(const char *, DWORD_PTR, void **), (WINAPI *add)(void *, const char *, DWORD_PTR, void **);
        FARPROC f;
        if (!h) return -1;
        f = GetProcAddress(h, "PdhOpenQueryA"); memcpy(&open, &f, sizeof f);
        f = GetProcAddress(h, "PdhAddEnglishCounterA"); memcpy(&add, &f, sizeof f);
        f = GetProcAddress(h, "PdhCollectQueryData"); memcpy(&q.collect, &f, sizeof f);
        f = GetProcAddress(h, "PdhGetFormattedCounterArrayA"); memcpy(&q.get, &f, sizeof f);
        if (!open || !add || !q.collect || !q.get || open(NULL, 0, &q.query) || add(q.query, "\\GPU Engine(*)\\Utilization Percentage", 0, &q.counter)) { q.counter = NULL; return -1; }
    }
    if (!q.counter || q.collect(q.query)) return -1;
    DWORD size = 0, n = 0;
    (void)q.get(q.counter, PDH_FMT_DOUBLE, &size, &n, NULL);
    PDH_FMT_COUNTERVALUE_ITEM_A *v = size ? (PDH_FMT_COUNTERVALUE_ITEM_A *)malloc(size) : NULL;
    struct { const char *engine; double use; } sum[64];
    int m = 0, most = -1;
    if (v && !q.get(q.counter, PDH_FMT_DOUBLE, &size, &n, v)) for (DWORD k = 0; k < n; k++) {
        const char *engine = strstr(v[k].szName, "luid");            /* pid_12_luid_0x0_0x1_phys_0_eng_3_engtype_3D */
        if (!engine || v[k].FmtValue.CStatus > 1) continue;
        int z = 0;
        while (z < m && strcmp(sum[z].engine, engine)) z++;
        if (z == 64) continue;
        if (z == m) { sum[m].engine = engine; sum[m++].use = 0; }
        sum[z].use += v[k].FmtValue.doubleValue;
        if ((int)sum[z].use > most) most = (int)sum[z].use;
    }
    free(v);
    return most;
}
#elif defined(__APPLE__)
static int wk_card_system(void) {
    static struct {
        int asked, ok; const void *stats, *use, *busy;
        void *(*matching)(const char *); int (*services)(unsigned, void *, unsigned *); unsigned (*next)(unsigned); const void *(*property)(unsigned, const void *, const void *, unsigned);
        int (*release)(unsigned); const void *(*value)(const void *, const void *); unsigned char (*number)(const void *, long, void *); void (*drop)(const void *);
    } q;
    if (!q.asked) {
        q.asked = 1;
        void *io = v9_dlopen("/System/Library/Frameworks/IOKit.framework/IOKit"), *cf = v9_dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation"), *f;
        const void *(*text)(const void *, const char *, unsigned);
        if (!io || !cf) return -1;
#define WK_GET(h, name, to) f = v9_dlsym(h, name); if (!f) return -1; memcpy(&(to), &f, sizeof f)
        WK_GET(io, "IOServiceMatching", q.matching); WK_GET(io, "IOServiceGetMatchingServices", q.services); WK_GET(io, "IOIteratorNext", q.next);
        WK_GET(io, "IORegistryEntryCreateCFProperty", q.property); WK_GET(io, "IOObjectRelease", q.release); WK_GET(cf, "CFDictionaryGetValue", q.value);
        WK_GET(cf, "CFNumberGetValue", q.number); WK_GET(cf, "CFRelease", q.drop); WK_GET(cf, "CFStringCreateWithCString", text);
#undef WK_GET
        q.stats = text(NULL, "PerformanceStatistics", 0x08000100); q.use = text(NULL, "Device Utilization %", 0x08000100);      /* UTF-8 */
        q.busy = text(NULL, "GPU Activity(%)", 0x08000100);          /* cards of AMD say it here, and 0 in the other place */
        q.ok = q.stats && q.use && q.busy;
    }
    unsigned all = 0;
    int most = -1;
    if (!q.ok || q.services(0, q.matching("IOAccelerator"), &all) || !all) return -1;
    for (unsigned one; (one = q.next(all)); q.release(one)) {
        const void *d = q.property(one, q.stats, NULL, 0);
        for (int k = 0; d && k < 2; k++) {
            const void *n = q.value(d, k ? q.busy : q.use);
            int v = 0;
            if (n && q.number(n, 9, &v) && v > most) most = v;       /* 9: kCFNumberIntType */
        }
        if (d) q.drop(d);
    }
    q.release(all);
    return most;
}
#else
static int wk_card_system(void) { return -1; }
#endif
static int wk_card_ask(void) {
    int most = wk_card_system();
    if (!wk_nv.asked) wk_nv_find();
    for (unsigned k = 0; wk_nv.ok && k < wk_nv.n; k++) {
        WkNvUse u = {0, 0};
        if (wk_nv.card[k] && !wk_nv.use(wk_nv.card[k], &u) && (int)u.gpu > most) most = (int)u.gpu;
    }
    return most > 100 ? 100 : most;
}
/* percent, of the busiest one: which card a task means is not known here. -1: nobody says it. A driver that is slow to answer is asked less often: a fiftieth of the time at most */
static int wk_card_use(void) {
    static double next;
    static int last = -1;
    const double from = mono_now();
    if (from < next) return last;
    last = wk_card_ask();
    if (last < -1) last = -1;
    const double now = mono_now();
    next = now + 50 * (now - from) - 0.2;
    return last;
}
