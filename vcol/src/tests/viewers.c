/* viewers.c: the viewers of utils/viewers for tests/viewers.py. Every line of the input is a question for vcol_view (utils/viewing/viewing.h); behind "!" for vcol_link, "?" for vcol_office, "%" for vcol_ffmpeg, "/" for vcol_search. The answer is a line:
 * CODE MILLISECONDS JSON, or the message of the error. "&" or "@" and a number N in front: that many threads ask at the same time (see Many), and the answers are only counted: 0 MS {"ok":n,"no":n}. "=": the memory of the process: {"kb":n} */
#include "../backend/vcol.h"
#include "../backend/utils/viewing/viewing.h"
#include "../backend/utils/viewers/linker.h"
#include "../backend/utils/viewers/external/external.h"
#include "../backend/utils/viewers/regex/regex.h"

static int ask_one(const char *q, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    switch (n ? q[0] : 0) {
    case '!': return vcol_link(q + 1, n - 1, o, err, errlen);
    case '?': return vcol_office(q + 1, n - 1, o, err, errlen);
    case '%': return vcol_ffmpeg(q + 1, n - 1, o, err, errlen);
    case '/': return vcol_search(q + 1, n - 1, o, err, errlen);
    default: return vcol_view(q, n, o, err, errlen);
    }
}
/* the questions of a "&" line, with tabs between them. "&": thread k begins at question k and asks 20. "@": every thread asks all of them in their order, three times; $ stands for the view that it opened last */
typedef struct { char **q; int n, k, turns, own, ok, no; } Many;
static void *many(void *p) {
    Many *m = (Many *)p; unsigned long long view = 0;
    for (int k = 0; k < (m->own ? m->n * m->turns : 20); k++) {
        const char *q = m->q[(k + (m->own ? 0 : m->k)) % m->n], *d = m->own ? strchr(q, '$') : NULL; char *mine = NULL; WJBuf o = {0}; char e[600] = "";
        if (d) { mine = (char *)malloc(strlen(q) + 30); if (!mine) return NULL; sprintf(mine, "%.*s%llu%s", (int)(d - q), q, view, d + 1); q = mine; }
        if (ask_one(q, strlen(q), &o, e, sizeof e)) m->no++; else { m->ok++; if (o.n > 8 && !memcmp(o.p, "{\"view\":", 8) && strstr(q, "\"open\"")) view = strtoull((const char *)o.p + 8, NULL, 10); }
        free(o.p); free(mine);
    }
    return NULL;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
int main(void) {
    char *line = NULL; size_t cap = 0; ssize_t got;
    while ((got = getline(&line, &cap, stdin)) > 0) {
        while (got && (line[got - 1] == '\n' || line[got - 1] == '\r')) line[--got] = 0;
        if (!got) continue;
        WJBuf o = {0}; char e[2000] = ""; const double t = now(); int rc = 0;
        if (line[0] == '=') {
            long kb = 0; char s[200]; FILE *f = fopen("/proc/self/status", "r"); while (f && fgets(s, sizeof s, f)) if (!strncmp(s, "VmRSS:", 6)) kb = atol(s + 6); if (f) fclose(f);
            printf("0 0 {\"kb\":%ld}\n", kb); fflush(stdout); continue;
        }
        if (line[0] == '&' || line[0] == '@') {
            char *q, *all[64]; const long n = strtol(line + 1, &q, 10); Many m[64]; pthread_t th[64]; int ok = 0, no = 0, many_ = 0;
            for (char *e; many_ < 64; q = e + 1) { all[many_++] = q; e = strchr(q, '\t'); if (!e) break; *e = 0; }
            for (long k = 0; k < n && k < 64; k++) { m[k] = (Many){all, many_, (int)k, 3, line[0] == '@', 0, 0}; if (pthread_create(&th[k], NULL, many, &m[k])) return 3; }
            for (long k = 0; k < n && k < 64; k++) { pthread_join(th[k], NULL); ok += m[k].ok; no += m[k].no; }
            printf("0 %.1f {\"ok\":%d,\"no\":%d}\n", now() - t, ok, no); fflush(stdout); continue;
        }
        rc = ask_one(line, (uint64_t)got, &o, e, sizeof e);
        printf("%d %.1f ", rc, now() - t);
        if (rc) { for (char *p = e; *p; p++) if (*p == '\n') *p = ' '; fputs(e, stdout); } else for (uint64_t k = 0; k < o.n; k++) putchar(o.p[k] == '\n' ? ' ' : o.p[k]);
        putchar('\n'); fflush(stdout); free(o.p);
    }
    free(line); return 0;
}
