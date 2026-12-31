/* companion.h: tests that read or replace what belongs to a data file byte for byte: it lies beside the data (older folders) or in the Config.vcol of the folder. Include it behind vcol.h */
#ifndef VCOL_TEST_COMPANION_H
#define VCOL_TEST_COMPANION_H
#include "../backend/utils/config/config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int co_ask(const char *p, const char *what, const char *to) {
    char q[3000], e[600], at[1100]; const char *n = strrchr(p, '/'); WJBuf w = {0};
    if (n) snprintf(at, sizeof at, "%.*s", (int)(n - p), p); else strcpy(at, ".");
    snprintf(q, sizeof q, "{\"do\":\"%s\",\"name\":\"%s\"%s%s%s}", what, n ? n + 1 : p, to ? ",\"to\":\"" : "", to ? to : "", to ? "\"" : "");
    for (char *c = q; *c; c++) if (*c == '\\') *c = '/';            /* a folder of Windows: no escapes in JSON */
    const int rc = vcol_config(at, q, strlen(q), &w, e, sizeof e); free(w.p); return rc;
}
static uint8_t *co_disk(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); *n = 0; if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); uint8_t *b = (uint8_t *)malloc(*n + 1); if (fread(b, 1, *n, f) != *n) *n = 0;
    fclose(f); return b;
}
static inline uint8_t *co_slurp(const char *p, size_t *n) {
    char t[1300]; uint8_t *b = co_disk(p, n); if (b) return b;
    snprintf(t, sizeof t, "%s.out", p); remove(t); if (co_ask(p, "out", t)) return NULL;
    b = co_disk(t, n); remove(t); return b;
}
/* nothing takes away what belongs to a data file: here the data is somewhere else for a moment */
static inline void co_gone(const char *p) {
    char v[1200], x[1210]; const char *n = strrchr(p, '.'); snprintf(v, sizeof v, "%.*s.vcol", (int)(n - p), p); snprintf(x, sizeof x, "%s-aside", v); const int is = !rename(v, x);
    remove(p); if (co_ask(p, "drop", NULL) && strlen(p) > 8 && !strcmp(p + strlen(p) - 8, ".ptn.lku")) { static int no; char to[300]; const char *b = strrchr(p, '/'); b = b ? b + 1 : p; snprintf(to, sizeof to, "%.*s-aside-%d.ptn.lku", (int)(strlen(b) - 8), b, ++no); (void)co_ask(p, "rename", to); }      /* a lookup file is only put aside */
    if (is) (void)rename(x, v);
}
static inline void co_spill(const char *p, const void *b, size_t n) { co_gone(p); FILE *f = fopen(p, "wb"); if (f) { fwrite(b, 1, n, f); fclose(f); } }
static inline void co_copy(const char *a, const char *b) { size_t n; uint8_t *x = co_slurp(a, &n); if (x) co_spill(b, x, n); else printf("no copy\n"); free(x); }
#endif
