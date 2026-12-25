/* kernels/router/os.c: how many processors this process may use. Part of vcol.c, which includes it. */
#ifdef __linux__
#include <sched.h>
/* a quota of the group this process is in, as containers have it: processors, rounded up; 0: none */
static long quota_of_group(void) {
    long most = 0; double q = 0, p = 0; char t[64];
    FILE *f = fopen("/sys/fs/cgroup/cpu.max", "re");
    if (f) { if (fgets(t, sizeof t, f) && sscanf(t, "%lf %lf", &q, &p) == 2 && q > 0 && p > 0) most = (long)ceil(q / p); fclose(f); return most; }
    if ((f = fopen("/sys/fs/cgroup/cpu/cpu.cfs_quota_us", "re"))) { if (!fgets(t, sizeof t, f) || sscanf(t, "%lf", &q) != 1) q = 0; fclose(f); }
    if (q > 0 && (f = fopen("/sys/fs/cgroup/cpu/cpu.cfs_period_us", "re"))) { if (fgets(t, sizeof t, f) && sscanf(t, "%lf", &p) == 1 && p > 0) most = (long)ceil(q / p); fclose(f); }
    return most;
}
#endif
static long cpus_known;
static void cpus_ask(void) {
    long n = v9_ncpus();
#ifdef __linux__
    cpu_set_t s;
    if (!sched_getaffinity(0, sizeof s, &s)) { const long m = CPU_COUNT(&s); if (m > 0 && m < n) n = m; }
    const long q = quota_of_group();
    if (q > 0 && q < n) n = q;
#endif
    cpus_known = n < 1 ? 1 : n;
}
static inline int cpus_allowed(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, cpus_ask); return (int)cpus_known; }
