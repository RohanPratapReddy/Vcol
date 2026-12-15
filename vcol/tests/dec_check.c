/* v9e_condition on a decimal64 column: exact parsing of condition values (strings, integers, floats), rounding of range bounds, overflow and malformed text.
 * Build with the sanitizers (make asan9). Usage: dec_check */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../native/vcol9_engine.h"
#include "../native/vcol9_read.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static V9ColInfo CI = {0, V9_NO_COL, 0, 0, 4, 8, 0, 2};          /* a plain i8 column with 2 decimal places */

/* equality: returns 1 and *out when the value maps to a stored integer, 0 when nothing can match */
static int eq_str(const char *s, int64_t *out) {
    V9Where w; memset(&w, 0, sizeof w);
    w.vt = V9W_STR; w.s = (const uint8_t *)s; w.slen = strlen(s); w.unit = -1;
    V9Pred p[2]; uint32_t n; V9TextCond tc; int dead;
    v9e_condition(&CI, &w, p, &n, &tc, &dead);
    if (dead || n != 1) return 0;
    *out = p[0].i;
    return 1;
}

/* range with one bound: returns 0 empty / 1 ok, the bound in *out (inclusive, stored units) */
static int rng(const char *s, int hi, int open, int64_t *out, int *has) {
    V9Where w; memset(&w, 0, sizeof w);
    w.unit = -1; w.unit2 = -1;
    w.op = V9P_RANGE | (hi ? V9P_HI | (open ? V9P_HIX : 0) : V9P_LO | (open ? V9P_LOX : 0));
    if (hi) { w.vt2 = V9W_STR; w.s2 = (const uint8_t *)s; w.slen2 = strlen(s); } else { w.vt = V9W_STR; w.s = (const uint8_t *)s; w.slen = strlen(s); }
    V9Pred p[2]; uint32_t n; V9TextCond tc; int dead;
    v9e_condition(&CI, &w, p, &n, &tc, &dead);
    *has = 0;
    if (dead) return 0;
    if (n != 1) return 1;
    *has = (p[0].op & (hi ? V9P_HI : V9P_LO)) != 0;
    *out = hi ? p[0].i2 : p[0].i;
    return 1;
}

int main(void) {
    int64_t v; int has;
    CHECK(eq_str("12.34", &v) && v == 1234);
    CHECK(eq_str("-12.34", &v) && v == -1234);
    CHECK(eq_str("+0.5", &v) && v == 50);
    CHECK(eq_str("7", &v) && v == 700);
    CHECK(eq_str("1.2E+1", &v) && v == 1200);
    CHECK(eq_str("1.234E+2", &v) && v == 12340);
    CHECK(eq_str("1E-2", &v) && v == 1);
    CHECK(eq_str("0.000", &v) && v == 0);
    CHECK(eq_str("-0", &v) && v == 0);
    CHECK(eq_str("12.340", &v) && v == 1234);                            /* trailing zeros do not matter */
    CHECK(!eq_str("12.345", &v));                                         /* a third place: not a stored value */
    CHECK(!eq_str("1E-3", &v));
    CHECK(!eq_str("", &v) && !eq_str("-", &v) && !eq_str(".", &v) && !eq_str("abc", &v) && !eq_str("1.2.3", &v) && !eq_str("1e", &v) && !eq_str("1e+", &v) && !eq_str("12 ", &v));
    CHECK(!eq_str("NaN", &v));
    CHECK(!eq_str("Infinity", &v) && !eq_str("-Infinity", &v));
    CHECK(eq_str("92233720368547758.07", &v) && v == INT64_MAX);          /* the largest stored value */
    CHECK(!eq_str("92233720368547758.08", &v));
    CHECK(eq_str("-92233720368547758.08", &v) && v == INT64_MIN);
    CHECK(!eq_str("-92233720368547758.09", &v));
    CHECK(!eq_str("1E+60", &v) && !eq_str("1E+100000000", &v) && !eq_str("1E-100000000", &v));
    CHECK(!eq_str("123456789012345678901234567890123456789012345678901234567890", &v));
    CHECK(eq_str("0.0000000000000000000000000000000000000000000000000000", &v) && v == 0);
    CHECK(eq_str("0E+999", &v) && v == 0);
    /* floats and integers */
    {
        V9Where w; memset(&w, 0, sizeof w); w.unit = -1;
        V9Pred p[2]; uint32_t n; V9TextCond tc; int dead;
        w.vt = V9W_FLOAT; w.d = 0.1; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(!dead && n == 1 && p[0].i == 10);
        w.d = 0.125; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(dead);                   /* 0.125 has three places */
        w.d = NAN; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(dead);
        w.d = INFINITY; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(dead);
        w.d = 1e30; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(dead);
        w.vt = V9W_INT; w.i = 5; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(!dead && p[0].i == 500);
        w.i = INT64_MAX; v9e_condition(&CI, &w, p, &n, &tc, &dead); CHECK(dead);                 /* times 100 overflows */
    }
    /* ranges: lower bounds round up, upper bounds round down, open bounds step inward */
    CHECK(rng("1.005", 0, 0, &v, &has) && has && v == 101);               /* >= 1.005 -> stored >= 1.01 */
    CHECK(rng("1.005", 0, 1, &v, &has) && has && v == 101);               /* >  1.005 -> stored >= 1.01 */
    CHECK(rng("1.00", 0, 0, &v, &has) && has && v == 100);
    CHECK(rng("1.00", 0, 1, &v, &has) && has && v == 101);                /* >  1.00  -> stored >= 1.01 */
    CHECK(rng("1.005", 1, 0, &v, &has) && has && v == 100);               /* <= 1.005 -> stored <= 1.00 */
    CHECK(rng("1.005", 1, 1, &v, &has) && has && v == 100);
    CHECK(rng("1.00", 1, 1, &v, &has) && has && v == 99);                 /* <  1.00  -> stored <= 0.99 */
    CHECK(rng("-1.005", 0, 0, &v, &has) && has && v == -100);             /* >= -1.005 -> stored >= -1.00 */
    CHECK(rng("-1.005", 1, 0, &v, &has) && has && v == -101);             /* <= -1.005 -> stored <= -1.01 */
    CHECK(!rng("1E+30", 0, 0, &v, &has));                                 /* lower bound beyond every value: empty */
    CHECK(rng("-1E+30", 0, 0, &v, &has) && has && v == INT64_MIN);       /* below every value: no real bound */
    CHECK(rng("1E+30", 1, 0, &v, &has) && has && v == INT64_MAX);
    CHECK(!rng("-1E+30", 1, 0, &v, &has));
    CHECK(!rng("Infinity", 0, 0, &v, &has));
    CHECK(rng("-Infinity", 0, 0, &v, &has) && !has);
    CHECK(!rng("junk", 0, 0, &v, &has));                                  /* an error, reported as dead */
    printf(bad ? "dec-FAILED %d\n" : "dec-ok\n", bad);
    return bad != 0;
}
