/* make_hosts.c: writes hosts_data.h, the bytes of the hosts that `vcol addon attach` lays out (attach.c), so that every compiler carries them, also those without #embed.
 *
 *     cc -O2 -o make_hosts make_hosts.c
 *     ./make_hosts HOSTS PYHELP OUT            writes OUT
 *     ./make_hosts --check HOSTS PYHELP OUT    exit 1 when OUT does not agree with the files any more
 *
 * HOSTS is this folder, PYHELP is sdks/python/vcol_addon.py. A program of its own: not a part of vcol.c. What it writes belongs into git; `make hosts` runs it, `make check-hosts` checks.
 * Needs nothing but a C compiler. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void stop(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); exit(2); }

typedef struct { char *p; size_t n, cap; } Buf;
static void put(Buf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; if (!(b->p = realloc(b->p, b->cap))) stop("out of memory"); }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void say(Buf *b, const char *f, ...) { char t[512]; va_list a; va_start(a, f); const int n = vsnprintf(t, sizeof t, f, a); va_end(a); if (n < 0 || (size_t)n >= sizeof t) stop("line too long"); put(b, t, (size_t)n); }

static Buf slurp(const char *path) {
    Buf b = {0}; FILE *f = fopen(path, "rb"); if (!f) stop("%s: cannot be read", path);
    char t[65536]; size_t n; while ((n = fread(t, 1, sizeof t, f))) put(&b, t, n);
    if (ferror(f)) stop("%s: cannot be read", path);
    fclose(f); if (memchr(b.p ? b.p : "", 0, b.n)) stop("%s: has a zero byte, and is carried as text", path);
    size_t w = 0; for (size_t k = 0; k < b.n; k++) if (b.p[k] != '\r') b.p[w++] = b.p[k];      /* a checkout with CRLF (Windows) gives the same bytes: the hosts are Unix text */
    b.n = w; if (b.p) b.p[w] = 0; return b;
}

int main(int argc, char **argv) {
    int check = argc > 1 && !strcmp(argv[1], "--check"); if (check) argv++, argc--;
    if (argc != 4) stop("usage: make_hosts [--check] HOSTS PYHELP OUT");
    static const struct { const char *name, *file; } all[] = {{"vlb_py", "python/host.py"}, {"vlb_pyhelp", NULL}, {"vlb_node", "node/host.mjs"}, {"vlb_java", "java/Host.java"},
                                                             {"vlb_ruby", "ruby/host.rb"}, {"vlb_cpp", "cpp/values.hpp"}, {"vlb_rust", "rust/host.rs"}};
    Buf o = {0};
    say(&o, "/* hosts_data.h: written by make_hosts.c from the files of this folder and sdks/python/vcol_addon.py; do not change it by hand. `make hosts` writes it anew, `make check-hosts` checks it */\n");
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) {
        char path[4096];
        if (all[k].file) { if (snprintf(path, sizeof path, "%s/%s", argv[1], all[k].file) >= (int)sizeof path) stop("path too long"); }
        else if (snprintf(path, sizeof path, "%s", argv[2]) >= (int)sizeof path) stop("path too long");
        Buf f = slurp(path);
        say(&o, "static const char %s[] = {      /* %s, %zu bytes */\n", all[k].name, all[k].file ? all[k].file : "sdks/python/vcol_addon.py", f.n);
        for (size_t i = 0; i < f.n; i++) say(&o, "%s0x%02x,%s", i % 16 ? "" : "    ", (unsigned char)f.p[i], i % 16 == 15 || i + 1 == f.n ? "\n" : "");
        say(&o, "    0};\n");
        free(f.p);
    }
    if (check) {
        FILE *f = fopen(argv[3], "rb"); if (!f) { fprintf(stderr, "%s is missing: make hosts\n", argv[3]); return 1; }
        fclose(f); Buf have = slurp(argv[3]);
        if (have.n != o.n || memcmp(have.p, o.p, o.n)) { fprintf(stderr, "%s does not agree with the hosts any more: make hosts\n", argv[3]); return 1; }
        return 0;
    }
    FILE *f = fopen(argv[3], "wb"); if (!f || fwrite(o.p, 1, o.n, f) != o.n || fclose(f)) stop("%s: cannot be written", argv[3]);
    return 0;
}
