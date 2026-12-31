/* uid.c: uids of files (utils/os/uid.c): no value twice, whatever happens to idx.mmap and to the programs that count. uid FOLDER. Not on Windows (fork) */
#include "../backend/vcol.h"
#include "../backend/utils/os/uid.h"
#include <openssl/sha.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
static int bad, all; static char dir[600], file[700];
#define IS(x, ...) do { all++; if (!(x)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); fflush(stdout); } } while (0)
static int cmp(const void *a, const void *b) { return memcmp(a, b, 32); }
static size_t twice(uint8_t (*v)[32], size_t n) { qsort(v, n, 32, cmp); size_t t = 0; for (size_t k = 1; k < n; k++) t += !memcmp(v[k - 1], v[k], 32); return t; }
static void fresh(const char *name) { snprintf(file, sizeof file, "%s/%s", dir, name); mkdir(file, 0700); setenv("VCOL_DATA_DIR", file, 1); strcat(file, "/idx.mmap"); }
/* f in a new program, which has nothing taken yet; out is shared with it */
static int child(void (*f)(uint8_t (*)[32], int), uint8_t (*out)[32], int n) { fflush(stdout); const pid_t p = fork(); if (!p) { f(out, n); _exit(0); } int st = 0; waitpid(p, &st, 0); return st; }
static void count(uint8_t (*o)[32], int n) { for (int k = 0; k < n; k++) if (vcol_uid_count(o[k])) _exit(3); }
typedef struct { uint8_t (*o)[32]; int n; } Part;
static void *part(void *a) { Part *p = a; count(p->o, p->n); return NULL; }
static uint8_t (*shared(size_t n))[32] { void *p = mmap(NULL, n * 32, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); if (p == MAP_FAILED) { perror("mmap"); exit(2); } return p; }
static void state(uint8_t *s, uint64_t gen, const uint8_t next[32]) { memset(s, 0, 96); memcpy(s, "VIDX\1", 5); memcpy(s + 16, &gen, 8); memcpy(s + 32, next, 32); SHA256(s, 64, s + 64); }
static void put(const uint8_t b[4096]) { FILE *f = fopen(file, "wb"); if (!f || fwrite(b, 1, 4096, f) != 4096) { perror(file); exit(2); } fclose(f); }
static void get(uint8_t b[4096]) { FILE *f = fopen(file, "rb"); memset(b, 0, 4096); if (!f || fread(b, 1, 4096, f) != 4096) IS(0, "%s cannot be read", file); if (f) fclose(f); }
static void from(const uint8_t next[32]) { uint8_t b[4096] = {0}; state(b, 1, next); state(b + 2048, 2, next); put(b); }      /* the next value is this one */

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    snprintf(dir, sizeof dir, "%s", argv[1]);
    enum { PROGS = 8, THREADS = 8, EACH = 12500 };
    {                                                                 /* programs and threads against each other */
        fresh("many"); const size_t n = (size_t)PROGS * THREADS * EACH; uint8_t (*v)[32] = shared(n);
        for (int p = 0; p < PROGS; p++) if (!fork()) {
            pthread_t t[THREADS]; Part a[THREADS];
            for (int k = 0; k < THREADS; k++) { a[k] = (Part){v + ((size_t)p * THREADS + k) * EACH, EACH}; pthread_create(&t[k], NULL, part, &a[k]); }
            for (int k = 0; k < THREADS; k++) pthread_join(t[k], NULL);
            _exit(0);
        }
        int st, wrong = 0; while (wait(&st) > 0) wrong |= st;
        IS(!wrong, "a program failed"); const size_t t = twice(v, n); IS(!t, "%zu of %zu values twice", t, n);
        munmap(v, n * 32);
    }
    {                                                                 /* a child does not go on with what its parent has taken */
        fresh("fork"); uint8_t (*v)[32] = shared(300);
        count(v, 100); IS(!child(count, v + 100, 100), "the child"); count(v + 200, 100); IS(!twice(v, 300), "parent and child gave the same");
        munmap(v, 300 * 32);
    }
    {                                                                 /* the end of the numbers, and carries */
        fresh("end"); uint8_t (*v)[32] = shared(1100), a[32], want[32];
        memset(a, 0xFF, 32); from(a); child(count, v, 3);
        memset(want, 0, 32); IS(!memcmp(v[0], a, 32) && !memcmp(v[1], want, 32), "behind the last comes 0"); want[0] = 1; IS(!memcmp(v[2], want, 32), "then 1");
        a[0] = 0xF6; from(a); child(count, v, 1100);                  /* the last 10, then over the end; the second block too */
        int wrong = 0; memcpy(want, a, 32); for (int k = 0; k < 1100; k++) { wrong += memcmp(v[k], want, 32) != 0; vcol_uid_add(want, 1); }
        IS(!wrong && want[0] == ((1100 - 10) & 255) && want[1] == ((1100 - 10) >> 8) && !want[2], "%d wrong ones over the end", wrong); IS(!twice(v, 1100), "over the end one came twice");
        for (int full = 8; full <= 24; full += 8) { memset(a, 0, 32); memset(a, 0xFF, (size_t)full); a[full] = 7; from(a); child(count, v, 2); memset(want, 0, 32); want[full] = 8; IS(!memcmp(v[1], want, 32), "carry over %d bytes", full); }
        munmap(v, 1100 * 32);
    }
    {                                                                 /* every byte of the file damaged, both states */
        fresh("damage"); uint8_t (*v)[32] = shared(4), b[4096]; int again = 0, none = 0;
        for (int turn = 0; turn < 2; turn++) {
            child(count, v, 1); get(b);                               /* the newest value that was given */
            for (int k = 0; k < 4096; k = k == 95 ? 2048 : k == 2143 ? 4096 : k + 1) {
                uint8_t c[4096], low[32]; memcpy(c, b, 4096); c[k] ^= 0x40; put(c);
                none += child(count, v + 1, 1) != 0; memcpy(low, v[0], 32); vcol_uid_add(low, 1024);
                again += memcmp(v[1], low, 32) && memcmp(v[1], (vcol_uid_add(low, 1024), low), 32);      /* the block that comes next, or the one behind it: never this one or one before */
            }
            put(b);
        }
        int near = 0, steps = 0;                                      /* damage, a repair, some blocks, damage again: whatever is hit, and however long it goes on */
        for (int k = 0; k < 400; k++) {
            uint8_t c[4096], low[32]; get(c);
            if (k % 3) { c[(k * 7 % 96) + (k & 1 ? 2048 : 0)] ^= 1; put(c); }
            memcpy(low, v[k ? 1 : 0], 32); none += child(count, v + 1, 1) != 0; int on = 0; for (int q = 0; q < 2; q++) { vcol_uid_add(low, 1024); on |= !memcmp(low, v[1], 32); } near += on; steps++;
        }
        IS(near == steps, "%d of %d steps went on where the last one ended", near, steps);
        IS(!none && !again, "%d not given, %d not in one of the next two blocks", none, again);
        memset(b, 0x5A, 4096); put(b); IS(!child(count, v, 2) && memcmp(v[0], v[1], 32), "both states damaged"); get(b); IS(!memcmp(b, "VIDX\1", 5), "it is made anew");
        FILE *f = fopen(file, "wb"); if (f) fclose(f);
        IS(!child(count, v, 1), "an empty file"); unlink(file); IS(!child(count, v + 1, 1) && memcmp(v[0], v[1], 32), "the file is gone: another random number");
        get(b); b[4] = 2; SHA256(b, 64, b + 64); put(b); uint8_t c[4096]; IS(!child(count, v, 1), "a later form"); get(c); IS(!memcmp(b, c, 4096), "a later form was written over");
        munmap(v, 4 * 32);
    }
    {                                                                 /* the folder cannot be written, or is none */
        uint8_t (*v)[32] = shared(2);
        snprintf(file, sizeof file, "%s/plain", dir); FILE *f = fopen(file, "wb"); if (f) fclose(f); setenv("VCOL_DATA_DIR", file, 1);
        IS(!child(count, v, 1) && !child(count, v + 1, 1) && memcmp(v[0], v[1], 32), "a file in the place of the folder");
        fresh("closed"); char d[700]; snprintf(d, sizeof d, "%s/closed", dir); chmod(d, 0500);
        IS(!child(count, v, 1) && !child(count, v + 1, 1) && memcmp(v[0], v[1], 32), "a folder without the right to write"); chmod(d, 0700); munmap(v, 2 * 32);
    }
    {                                                                 /* killed anywhere: whoever comes next gives none of the values that were given */
        fresh("kill"); enum { RUNS = 150, MOST = 60000 }; uint8_t (*v)[32] = shared((size_t)RUNS * MOST); size_t n = 0;
        struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); (void)child(count, v, 1); clock_gettime(CLOCK_MONOTONIC, &t1); memset(v, 0, 32); fresh("kill");
        const long first = (t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000, span = 9000 + 2 * (first < 100000 ? first : 100000);      /* on a busy computer the first value takes longer than all of the test should */
        for (int r = 0; r < RUNS; r++) {
            uint8_t (*o)[32] = v + (size_t)r * MOST; const pid_t p = fork();
            if (!p) { count(o, MOST); _exit(0); }
            usleep((useconds_t)(r * 131L * span / 9000 % span)); kill(p, SIGKILL); waitpid(p, NULL, 0);
            static const uint8_t zero[32]; int k = 0; while (k < MOST && memcmp(o[k], zero, 32)) k++;
            if (k && k < MOST) k--;                                   /* the last one may be half written */
            memmove(v + n, o, (size_t)k * 32);
            n += (size_t)k;
        }
        const size_t t = twice(v, n); IS(n > 1000 && !t, "%zu of %zu values twice", t, n); printf("  killed %d times, %zu values\n", RUNS, n); munmap(v, (size_t)RUNS * MOST * 32);
    }
    {                                                                 /* the uid itself */
        fresh("whole"); uint8_t h[32], a[64], b[64]; memset(h, 9, 32);
        IS(!vcol_uid_new(h, a) && !vcol_uid_new(h, b), "a uid"); IS(!memcmp(a, h, 32) && !memcmp(b, h, 32) && memcmp(a, b, 64), "the same first hash, two uids"); vcol_uid_add(a + 32, 1); IS(!memcmp(a, b, 64), "one more");
    }
    printf("uid: %d checks, %d failed\n", all, bad);
    return bad != 0;
}
