/* utils/os/uid.c: a uid of 64 bytes for a new file, which it keeps for ever. Part of vcol.c, after utils/os/os.c.
 *
 *    0..31  the first hash of the file: its header hash with these 64 bytes as zero
 *   32..63  a counter, little-endian, one more for every file: two empty files have the same first hash
 *
 * THE COUNTER lies in idx.mmap in the data folder of Vcol (vos_dir, VOS_DATA). It begins at a random number, so that two computers do not count alike, and only goes up; behind the last value comes 0.
 *   No value is given twice, also not that of a file that was deleted: a copy of it may still be there.
 * THE FILE, 4096 bytes: two states of 96 bytes, at 0 and 2048:
 *   "VIDX" | u8 form = 1 | zeros up to 16 | u64 generation | zeros up to 32 | next value 32 | SHA-256 of these 64 bytes
 *   A change goes over the older one. A program takes UID_BLOCK values with one flush and gives them out from memory; what is left at its end is lost.
 * WHAT CAN GO WRONG: one state alone is right: the other one may have been the newer, so one block is left out, and both are written anew: they are never more than one block apart. None is right, or the folder cannot be written: a new random beginning. Making a file
 *   never fails because of this file. A form that is not known here is left as it is.
 */
#include "uid.h"

#define UID_FILE "idx.mmap"
#define UID_BLOCK 1024u
#define UID_STATE 96
#define UID_SECOND 2048
#define UID_SIZE 4096

typedef struct { uint8_t next[32]; uint32_t left; } UidHeld;         /* what this program has taken and not given out yet */
static UidHeld uid_held;
static pthread_mutex_t uid_mu = PTHREAD_MUTEX_INITIALIZER;
#ifndef _WIN32
static void uid_forked(void) { pthread_mutex_init(&uid_mu, NULL); uid_held.left = 0; }      /* the values belong to the parent: both would give the same ones */
static void uid_watch(void) { pthread_atfork(NULL, NULL, uid_forked); }
static pthread_once_t uid_once = PTHREAD_ONCE_INIT;
#define UID_WATCH() pthread_once(&uid_once, uid_watch)
#else
#define UID_WATCH() (void)0
#endif

/* a number of 256 bits, little-endian, plus n; behind the last one comes 0 */
void vcol_uid_add(uint8_t v[32], uint32_t n) {
    uint64_t c = n;
    for (int k = 0; k < 32 && c; k++) { c += v[k]; v[k] = (uint8_t)c; c >>= 8; }
}
/* 1: right, 0: not, -1: right, but of a later release */
static int uid_state_ok(const uint8_t *s) {
    uint8_t d[32];
    v9_sha256(s, 64, d);
    if (memcmp(s, "VIDX", 4) || memcmp(s + 64, d, 32)) return 0;
    if (s[4] != 1) return -1;
    for (int k = 5; k < 32; k++) if ((k < 16 || k > 23) && s[k]) return -1;
    return 1;
}
static void uid_state_put(uint8_t s[UID_STATE], uint64_t gen, const uint8_t next[32]) {
    memset(s, 0, UID_STATE);
    memcpy(s, "VIDX\1", 5); hdr_p64(s + 16, gen); memcpy(s + 32, next, 32);
    v9_sha256(s, 64, s + 64);
}
/* the next block out of an open file whose lock we have. 0, or -1: it cannot be done with this file */
static int uid_take(int fd, uint8_t first[32]) {
    uint8_t b[UID_SIZE] = {0}, next[32];
    V9Stat st;
    if (v9_fstat(fd, &st)) return -1;
    if (st.st_size && hdr_rd(fd, b, (uint64_t)st.st_size < UID_SIZE ? (uint64_t)st.st_size : UID_SIZE, 0)) return -1;
    const int ok[2] = {uid_state_ok(b), uid_state_ok(b + UID_SECOND)};
    if (ok[0] < 0 || ok[1] < 0) return -1;
    const uint64_t g[2] = {ok[0] ? hdr_g64(b + 16) : 0, ok[1] ? hdr_g64(b + UID_SECOND + 16) : 0};
    uint64_t gen = 0; int over = 0, both = 1;                        /* over: which of the two is written */
    if (!ok[0] && !ok[1]) { if (v9_random_bytes(first, 32)) return -1; }
    else {
        const int is = !ok[0] || (ok[1] && g[1] - g[0] < 1ull << 63) ? 1 : 0;      /* the newer one */
        gen = g[is]; over = !is;
        memcpy(first, b + (is ? UID_SECOND : 0) + 32, 32);
        both = !ok[over] || g[over] + 1 != gen;
        if (both) vcol_uid_add(first, UID_BLOCK);
    }
    memcpy(next, first, 32); vcol_uid_add(next, UID_BLOCK);
    uint8_t s[UID_STATE];
    if ((uint64_t)st.st_size != UID_SIZE && v9_ftruncate(fd, UID_SIZE)) return -1;
    for (int k = 0; k <= both; k++) {                                /* on the disk before one of the values is used; the second state only after the first */
        uid_state_put(s, gen + 1 + (uint64_t)k, next);
        if (hdr_wr(fd, s, UID_STATE, (over ^ k) ? UID_SECOND : 0) || v9_fsync(fd)) return -1;
    }
    return 0;
}
static int uid_more(uint8_t first[32]) {
    char *d = NULL, e[200];
    if (vos_dir(VOS_DATA, 1, &d, e, sizeof e)) return -1;
    char *p = vos_below(d, UID_FILE);
    if (!p) return -1;
    int rc = -1;
    const int fd = v9_open(p, (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0600);
    if (fd >= 0) {
        if (!v9_flock_ex(fd, 0)) { rc = uid_take(fd, first); v9_funlock(fd); }
        v9_close_fd(fd);
    }
    free(p);
    return rc;
}
/* one value of the counter. 0, or -1: this system gives no random numbers either */
int vcol_uid_count(uint8_t out[32]) {
    UID_WATCH();
    const int e = errno; int rc = 0;
    pthread_mutex_lock(&uid_mu);
    if (!uid_held.left) {
        if (uid_more(uid_held.next)) rc = v9_random_bytes(uid_held.next, 32) ? -1 : 0;      /* without the file: a random beginning for every block */
        if (!rc) uid_held.left = UID_BLOCK;
    }
    if (!rc) { memcpy(out, uid_held.next, 32); vcol_uid_add(uid_held.next, 1); uid_held.left--; }
    pthread_mutex_unlock(&uid_mu);
    errno = e;
    return rc;
}
/* first: the first hash of the file */
int vcol_uid_new(const uint8_t first[32], uint8_t out[64]) {
    memcpy(out, first, 32);
    return vcol_uid_count(out + 32);
}
