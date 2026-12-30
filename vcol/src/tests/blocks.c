/* What a frontend like a spreadsheet stands on: the functions of cells.c, commands on plain files, other files in a command, and queries that do not hold all rows in memory.
 *   blocks [FOLDER] */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/blocks/blocks.h"
#include "../backend/utils/utils.h"
#include "companion.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char er[600];
static uint64_t checks, failed;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { if (++failed < 30) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" | %s\n", er); } } } while (0)
static char dir[400], path[4][500];

/* ---- functions. The answers are those of the manual of Excel where it has such an example. NULL: an error, "": null */
static const struct { const char *e, *want; } fns[] = {
    {"xl_text(1234.567,'#,##0.00')", "1,234.57"},
    {"xl_text(0.285,'0.0%')", "28.5%"},
    {"xl_text(-5,'0;(0)')", "(5)"},
    {"xl_text(0,'0;(0);\"-\"')", "-"},
    {"xl_text(date '2026-03-04','dddd, mmmm d, yyyy')", "Wednesday, March 4, 2026"},
    {"xl_text(timestamp '2026-03-04 15:07:09','h:mm AM/PM')", "3:07 PM"},
    {"xl_text(timestamp '2026-03-04 15:07:09','yyyy-mm-dd hh:mm:ss')", "2026-03-04 15:07:09"},
    {"xl_text(12200000,'0.00E+00')", "1.22E+07"},
    {"xl_text(1234,'00000')", "01234"},
    {"xl_text(0.5,'#.##')", ".5"},
    {"xl_text(12345678,'0.0,,\" M\"')", "12.3 M"},
    {"xl_text(-1234.5,'$#,##0.00')", "-$1,234.50"},
    {"xl_text(45000,'yyyy-mm-dd')", "2023-03-15"},
    {"xl_text('abc','@!')", "abc!"},
    {"xl_general(2.0::double precision)", "2"},
    {"xl_general(0.1::double precision+0.2)", "0.3"},
    {"xl_general(true)", "TRUE"},
    {"xl_value('1,234.5')", "1234.5"},
    {"xl_value('(12%)')", "-0.12"},
    {"iserror(xl_value('abc'))", "true"},
    {"iferror(1/0,'none')", "none"},
    {"iferror(null,'none')", ""},
    {"try(1/0)", ""},
    {"iferror(sqrt(-1),1/0)", NULL},
    {"xl_cmp('Abc','aBC')", "0"},
    {"xl_cmp(null,0)", "0"},
    {"xl_cmp(5,'a')", "-1"},
    {"xl_cmp(date '2026-01-02','2026-01-02')", "0"},
    {"xl_exact('a','A')", "false"},
    {"xl_match('Report 2026','rep*20?\?')", "true"},
    {"xl_match('a*b','a~*b')", "true"},
    {"xl_match('axb','a~*b')", "false"},
    {"xl_match('ünï','?N?')", "true"},
    {"xl_search('o','Hello world',6)", "8"},
    {"xl_find('W','Hello world')", NULL},
    {"xl_search('W*D','Hello world')", "7"},
    {"xl_substitute('a-b-c','-','+',2)", "a-b+c"},
    {"xl_substitute('a-b-c','-','')", "abc"},
    {"xl_before('a-b-c','-',-1)", "a-b"},
    {"xl_after('a-b-c','-')", "b-c"},
    {"xl_trim('  a   b ')", "a b"},
    {"xl_roundup(3.14159,3)", "3.142"},
    {"xl_roundup(-3.14159,1)", "-3.2"},
    {"xl_roundup(31415.92654,-2)", "31500"},
    {"xl_rounddown(-3.9,0)", "-3"},
    {"xl_mround(10,3)", "9"},
    {"xl_mround(1.3,0.2)", "1.4"},
    {"xl_ceiling(2.5,1)", "3"},
    {"xl_ceiling(-2.5,-2)", "-4"},
    {"xl_ceiling(-2.5,2)", "-2"},
    {"xl_floor(3.7,2)", "2"},
    {"xl_floor(-2.5,-2)", "-2"},
    {"xl_floor(0.234,0.01)", "0.23"},
    {"xl_even(1.5)", "2"},
    {"xl_even(-1)", "-2"},
    {"xl_odd(2)", "3"},
    {"xl_round(2.5)", "3"},
    {"xl_round(-1.475,2)", "-1.48"},
    {"xl_round(21.5,-1)", "20"},
    {"xl_roundup(1.1*3,1)", "3.3"},
    {"xl_roman(499)", "CDXCIX"},
    {"xl_arabic('mcmxii')", "1912"},
    {"xl_base(7,2,8)", "00000111"},
    {"xl_decimal('ff',16)", "255"},
    {"xl_edate(date '2026-01-31',1)", "2026-02-28"},
    {"xl_eomonth(date '2026-01-15',-1)", "2025-12-31"},
    {"xl_date(2026,14,1)", "2027-02-01"},
    {"xl_date(2026,1,0)", "2025-12-31"},
    {"xl_weekday(date '2008-02-14')", "5"},
    {"xl_weekday(date '2008-02-14',2)", "4"},
    {"xl_weekday(date '2008-02-14',3)", "3"},
    {"xl_weeknum(date '2012-03-09')", "10"},
    {"xl_weeknum(date '2012-03-09',2)", "11"},
    {"xl_weeknum(date '2012-03-09',21)", "10"},
    {"xl_networkdays(date '2012-10-01',date '2013-03-01')", "110"},
    {"xl_networkdays(date '2012-10-01',date '2013-03-01',date '2012-11-22',date '2012-12-04',date '2013-01-21')", "107"},
    {"xl_workday(date '2008-10-01',151)", "2009-04-30"},
    {"xl_workday(date '2008-10-01',151,date '2008-11-26',date '2008-12-04',date '2009-01-21')", "2009-05-05"},
    {"xl_workday(date '2026-03-07',-1)", "2026-03-06"},
    {"xl_datedif(date '2001-01-01',date '2003-01-01','Y')", "2"},
    {"xl_datedif(date '2001-06-01',date '2002-08-15','D')", "440"},
    {"xl_datedif(date '2001-06-01',date '2002-08-15','YD')", "75"},
    {"round(xl_yearfrac(date '2012-01-01',date '2012-07-30'),8)", "0.58055556"},
    {"round(xl_yearfrac(date '2012-01-01',date '2012-07-30',1),8)", "0.57650273"},
    {"round(xl_yearfrac(date '2012-01-01',date '2012-07-30',3),8)", "0.57808219"},
    {"xl_days360(date '2011-01-01',date '2011-12-31')", "360"},
    {"xl_days360(date '2011-01-30',date '2011-02-01')", "1"},
    {"xl_value(date '2008-01-01')", "39448"},
    {"round(xl_pmt(0.08/12,10,10000),2)", "-1037.03"},
    {"round(xl_pv(0.08/12,240,500),2)", "-59777.15"},
    {"round(xl_fv(0.06/12,10,-200,-500,1),2)", "2581.4"},
    {"round(xl_nper(0.12/12,-100,-1000,10000,1),4)", "59.6739"},
    {"round(xl_rate(48,-200,8000),4)", "0.0077"},
    {"round(xl_ipmt(0.1/12,1,36,8000),2)", "-66.67"},
    {"round(xl_ppmt(0.1/12,1,24,2000),2)", "-75.62"},
    {"xl_sln(30000,7500,10)", "2250"},
    {"round(xl_syd(30000,7500,10,1),2)", "4090.91"},
    {"round(xl_ddb(2400,300,10,1,2),2)", "480"},
    {"round(xl_ddb(2400,300,10,10),2)", "22.12"},
    {"round(xl_effect(0.0525,4),7)", "0.0535427"},
    {"round(xl_nominal(0.053543,4),6)", "0.0525"},
    {"xl_textjoin(', ',true,'a',null,'b')", "a, b"},
    {"xl_join('x',2.0::double precision,null,true)", "x2TRUE"},
};
#include "type_list.h"
#include "math_list.h"
#include "media_list.h"
#include "block_list.h"
#include "block_formulas.h"
/* the first value of the first row, "!" and the message for an error */
static char *ask(Vdb *d, const char *sql) {
    static char out[4][2400]; static int at; char *o = out[at++ & 3]; VdbResult *r = NULL;
    er[0] = 0;
    if (vdb_query(d, sql, NULL, 0, &r, er, sizeof er)) { snprintf(o, 2000, "!%.1900s", er); er[0] = 0; return o; }
    const VdbCell *c = vdb_result_rows(r) ? vdb_result_cell(r, 0, 0) : NULL;
    if (!c) snprintf(o, 2000, "no rows"); else snprintf(o, 2000, "%.*s", (int)(c->n < 1900 ? c->n : 1900), c->n ? c->p : "");
    vdb_result_free(r);
    return o;
}
/* the same text, where numbers may differ in their last digits */
static int alike(const char *a, const char *b) {
    while (*a && *b) {
        if ((*a >= '0' && *a <= '9') || *a == '-') { char *x, *y; const double p = strtod(a, &x), q = strtod(b, &y); if (x > a && y > b) { if (!(fabs(p - q) <= 1e-7 * (1 + fabs(q)))) return 0; a = x; b = y; continue; } }
        if (*a++ != *b++) return 0;
    }
    return !*a && !*b;
}
/* damaged pictures and sounds: any answer or error is right, as long as the program goes on */
static uint64_t rng(void);
static void damaged(Vdb *d) {
    static const char *const with[] = {"length(media_info(x'%s')::text)", "length(media_tensor(x'%s')::text)", "length(media_convert(x'%s', 'png'))", "length(audio_samples(x'%s')::text)"};
    static char hex[8000], sql[9000]; uint64_t went = 0, all = 0;
    for (size_t f = 0; f < sizeof files_hex / sizeof *files_hex; f++) for (int turn = 0; turn < 150; turn++) {
        size_t n = strlen(files_hex[f]); memcpy(hex, files_hex[f], n + 1);
        if (turn % 5 == 0) n = (size_t)(rng() % (n / 2)) * 2; else for (int k = 0; k < 1 + turn % 4; k++) hex[rng() % (turn % 3 ? n < 240 ? n : 240 : n)] = "0123456789abcdef"[rng() % 16];
        hex[n] = 0; snprintf(sql, sizeof sql, "SELECT "); snprintf(sql + 7, sizeof sql - 7, with[turn % 3 == 2 && f == 8 ? 3 : turn % 3], hex); all++; went += *ask(d, sql) != '!';
    }
    CHECK(went > all / 10 && went < all, "%llu of %llu damaged files could be read", (unsigned long long)went, (unsigned long long)all);
}
/* ---- what a frontend asks for (utils/blocks) */
static int64_t member(const WJDoc *d, int64_t o, const char *key) { uint64_t *k, *v; int64_t r = -1; const uint32_t n = wj_items(d, (uint64_t)o, &k, &v); for (uint32_t i = 0; i < n; i++) if (d->node[k[i]].v.s.b == strlen(key) && !memcmp(d->text + d->node[k[i]].v.s.a, key, strlen(key))) r = (int64_t)v[i]; free(k); free(v); return r; }
static char *said(Vdb *d, const char *q, uint64_t n) { static WJBuf w; w.n = 0; const time_t t = time(NULL); const int rc = vcol_blocks_at((struct Vdb *)d, 1, q, n, &w, er, sizeof er); if (time(NULL) - t > 2) printf("slow, %d s: %.600s\n", (int)(time(NULL) - t), q); if (rc) { if (w.n) return "?"; return NULL; } wjb_put(&w, "", 1); return (char *)w.p; }
static void run_all(Vdb *d, const char *sql) { VdbResult *r = NULL; const char *rest = NULL; for (const char *s = sql; s && *s; s = rest) { rest = NULL; CHECK(!vdb_exec(d, s, NULL, 0, &rest, &r, er, sizeof er), "%.80s", s); vdb_result_free(r); r = NULL; } }
/* parameters, goals, what-if tables and conditional formats. p: "seek" fields are numbers that may differ in the last digits */
static double field(const char *t, const char *key) { char k[60]; snprintf(k, sizeof k, "\"%s\":", key); const char *p = t ? strstr(t, k) : NULL; return p ? strtod(p + strlen(k), NULL) : NAN; }
#define SMALL "\"table\":\"x\","
static void wishes(Vdb *d) {
    static const struct { const char *ask, *want; } q[] = {
        {"{" SMALL "\"parameters\":{\"least\":3000},\"steps\":[{\"do\":\"filter\",\"where\":{\"column\":\"v\",\"is\":\"greater\",\"value\":{\"parameter\":\"least\"}}},{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=[v]-LEAST\"},{\"do\":\"select\",\"columns\":[\"w\"]}]}", "\"rows\":[[1250],[250]]"},
        {"{" SMALL "\"parameters\":{\"m\":{\"value\":-2,\"min\":-5}},\"steps\":[{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=0-m^2-m\"},{\"do\":\"select\",\"columns\":[\"w\"]},{\"do\":\"limit\",\"count\":1}]}", "\"rows\":[[-2]]"},
        {"{" SMALL "\"parameters\":{\"t\":\"a \\\"b' c\"},\"steps\":[{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=t&\\\"!\\\"\"},{\"do\":\"select\",\"columns\":[\"w\"]},{\"do\":\"limit\",\"count\":1}]}", "\"rows\":[[\"a \\\"b' c!\"]]"},
        {"{" SMALL "\"parameters\":{\"l\":[4250,3250]},\"steps\":[{\"do\":\"filter\",\"where\":{\"column\":\"v\",\"is\":\"in\",\"values\":{\"parameter\":\"l\"}}},{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=[v]+1\"},{\"do\":\"select\",\"columns\":[\"w\"]}]}", "\"rows\":[[4251],[3251]]"},
        {"{" SMALL "\"parameters\":{\"j\":1},\"steps\":[{\"do\":\"rename\",\"names\":{\"v\":\"parameter\"}},{\"do\":\"limit\",\"count\":{\"parameter\":\"j\"}}]}", "\"rows\":[[-10000,\"2008-01-01\"]]"},
        {"{" SMALL "\"parameters\":{\"j\":1},\"steps\":[{\"do\":\"limit\",\"count\":{\"parameter\":\"k\"}}]}", NULL}, {"{" SMALL "\"parameters\":{\"1a\":1}}", NULL}, {"{" SMALL "\"parameters\":{\"a b\":1}}", NULL}, {"{" SMALL "\"parameters\":{\"a\":{\"min\":1}}}", NULL}, {"{" SMALL "\"parameters\":{\"a\":[[1]]}}", NULL}, {"{" SMALL "\"parameters\":[1]}", NULL}, {"{" SMALL "\"parameters\":{\"true\":1}}", NULL},
        /* one row, although nothing in it looks at the rows */
        {"{" SMALL "\"steps\":[{\"do\":\"group\",\"values\":[{\"formula\":\"=1+1\",\"name\":\"n\"}]}]}", "\"rows\":[[2]]"},
        {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1,\"b\":2},\"steps\":[{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=[v]*a+b\"}],\"rows\":{\"parameter\":\"a\",\"from\":0,\"to\":0.3,\"step\":0.1},\"columns\":{\"parameter\":\"b\",\"values\":[0,-1]},\"of\":{\"column\":\"w\"}}", "{\"rows\":{\"parameter\":\"a\",\"values\":[0,0.1,0.2,0.3]},\"columns\":{\"parameter\":\"b\",\"values\":[0,-1]},\"names\":[\"sum of w\"],\"cells\":[[0,-5],[300,295],[600,595],[900,895]]}"},
        {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1},\"steps\":[{\"do\":\"filter\",\"where\":\"=[v]>a\"}],\"rows\":{\"parameter\":\"a\",\"values\":[0,3000,99999]},\"of\":[{\"do\":\"count\"},{\"column\":\"v\",\"do\":\"max\",\"name\":\"top\"}]}", "{\"rows\":{\"parameter\":\"a\",\"values\":[0,3000,99999]},\"columns\":null,\"names\":[\"count\",\"top\"],\"cells\":[[4,4250],[2,4250],[0,null]]}"},
        {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1},\"rows\":{\"parameter\":\"b\",\"values\":[0]},\"of\":{\"do\":\"count\"}}", NULL}, {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1},\"rows\":{\"parameter\":\"a\",\"from\":0,\"to\":1,\"step\":0},\"of\":{\"do\":\"count\"}}", NULL}, {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1},\"rows\":{\"parameter\":\"a\",\"from\":0,\"to\":1e9,\"step\":1},\"of\":{\"do\":\"count\"}}", NULL},
        {"{\"do\":\"whatif\"," SMALL "\"parameters\":{\"a\":1},\"rows\":{\"parameter\":\"a\",\"values\":[1]}}", NULL}, {"{\"do\":\"seek\"," SMALL "\"parameters\":{\"a\":1},\"change\":\"b\",\"of\":{\"do\":\"count\"},\"goal\":1}", NULL}, {"{\"do\":\"seek\"," SMALL "\"parameters\":{\"a\":1},\"change\":\"a\",\"of\":{\"do\":\"count\"}}", NULL}, {"{\"do\":\"seek\"," SMALL "\"parameters\":{\"a\":\"x\"},\"change\":\"a\",\"of\":{\"do\":\"count\"},\"goal\":1}", NULL},
        /* rows 2750 4250 3250 2750 -10000 by value, largest first: 4250 3250 2750 2750 -10000 */
        {"{" SMALL "\"steps\":[{\"do\":\"sort\",\"by\":[\"-v\"]}],\"count\":4,\"formats\":[{\"column\":\"v\",\"where\":{\"column\":\"v\",\"is\":\"greater\",\"value\":4000},\"style\":{\"b\":1},\"stop\":true},{\"where\":\"=[v]>3000\"},{\"kind\":\"scale\",\"column\":\"v\"},{\"column\":\"v\",\"where\":{\"column\":\"v\",\"is\":\"duplicate\"}},{\"off\":true}]}",
            "\"formats\":[{\"format\":0,\"kind\":\"rule\",\"column\":\"v\",\"style\":{\"b\":1},\"rows\":[0]},{\"format\":1,\"kind\":\"rule\",\"column\":\"v\",\"style\":null,\"rows\":[1]},{\"format\":1,\"kind\":\"rule\",\"column\":\"t\",\"style\":null,\"rows\":[0,1]},{\"format\":2,\"kind\":\"scale\",\"column\":\"v\",\"style\":null,\"parts\":[null,"},
        {"{" SMALL "\"start\":1,\"count\":2,\"total\":true,\"formats\":[{\"where\":{\"column\":\"v\",\"is\":\"top\",\"count\":1}}]}", "\"formats\":[{\"format\":0,\"kind\":\"rule\",\"column\":null,\"style\":null,\"rows\":[1]}],\"more\":true,\"total\":5}"},
        {"{" SMALL "\"formats\":[{\"kind\":\"bar\"}]}", NULL}, {"{" SMALL "\"formats\":[{\"column\":\"none\",\"where\":\"=TRUE\"}]}", NULL}, {"{" SMALL "\"formats\":[7]}", NULL}, {"{" SMALL "\"formats\":[{}]}", NULL}
    };
    for (size_t k = 0; k < sizeof q / sizeof *q; k++) { const char *is = said(d, q[k].ask, strlen(q[k].ask)); CHECK(q[k].want ? is && strstr(is, q[k].want) : !is && *er, "%.300s: %.700s", q[k].ask, is ? is : "an error"); }
    static const struct { const char *what; double want, got; int found; } s[] = {      /* the value, the result */
        {"\"parameters\":{\"a\":3},\"of\":{\"formula\":\"=a*a*a-2*a\"},\"goal\":-7.5", -2.2951577742, -7.5, 1}, {"\"parameters\":{\"a\":1},\"of\":{\"formula\":\"=SUM([v])*a\"},\"goal\":12345", 4.115, 12345, 1}, {"\"parameters\":{\"a\":4},\"of\":{\"formula\":\"=SQRT(a)\"},\"goal\":1000", 1e6, 1000, 1}, {"\"parameters\":{\"a\":3},\"of\":{\"formula\":\"=a*a+1\"},\"goal\":0", 0, 1, 0},
        {"\"parameters\":{\"a\":{\"value\":0.1,\"min\":0,\"max\":0.5}},\"of\":{\"formula\":\"=a*10\"},\"goal\":9", 0.5, 5, 0}, {"\"parameters\":{\"a\":{\"value\":1,\"step\":1}},\"of\":{\"formula\":\"=a*7\"},\"goal\":80", 11, 77, 0}, {"\"parameters\":{\"a\":{\"value\":1,\"step\":1}},\"of\":{\"formula\":\"=a*7\"},\"goal\":84", 12, 84, 1}, {"\"parameters\":{\"a\":5},\"from\":0,\"to\":100,\"tolerance\":0.5,\"of\":{\"formula\":\"=EXP(a/10)\"},\"goal\":500", 62.146, 500, 1},
        {"\"parameters\":{\"a\":0},\"steps\":[{\"do\":\"filter\",\"where\":\"=[v]>a\"}],\"of\":{\"column\":\"v\",\"do\":\"sum\"},\"goal\":4250", 3250, 4250, 1}
    };
    for (size_t k = 0; k < sizeof s / sizeof *s; k++) {
        char a[700]; snprintf(a, sizeof a, "{\"do\":\"seek\"," SMALL "\"change\":\"a\",%s}", s[k].what); const char *is = said(d, a, strlen(a)); const double v = field(is, "value"), g = field(is, "result"), near = k == 7 ? 0.01 : k == 8 ? 0.31 : k == 3 ? 1e-3 : 1e-6;
        CHECK(is && fabs(v - s[k].want) <= near * fmax(1, fabs(s[k].want)) && fabs(g - s[k].got) <= (k == 7 ? 0.5 : 1e-6 * fmax(1, fabs(s[k].got))) && !strstr(is, "\"found\":true") == !s[k].found && field(is, "tries") <= 200, "%s: %.300s", a, is ? is : "an error");
    }
    /* damaged questions: any answer or a reason */
    for (size_t k = 0; k < sizeof q / sizeof *q + sizeof s / sizeof *s; k++) for (int turn = 0; turn < 12; turn++) {
        static const char bits[] = "[]{}()\"',;:=<>&+-*/^%@#!.0123456789abcxyzTRUE \\"; char a[3000]; const size_t own = sizeof q / sizeof *q; if (k < own) snprintf(a, sizeof a, "%s", q[k].ask); else snprintf(a, sizeof a, "{\"do\":\"seek\"," SMALL "\"change\":\"a\",%s}", s[k - own].what);
        size_t n = strlen(a); for (int z = 0; z <= turn % 3; z++) { const size_t at = rng() % n; if (turn % 4 == 3) { memmove(a + at, a + at + 1, n - at); n--; } else a[at] = bits[rng() % (sizeof bits - 1)]; }
        if (!said(d, a, n)) CHECK(*er, "no reason for %s", a);
    }
    /* sheets */
    WJBuf o = {0};
#define SHEET(q_) (o.n = 0, vdb_code_sheet(d, q_, &o, er, sizeof er))
    CHECK(!SHEET("{\"do\":\"save\",\"name\":\"big\",\"table\":\"x\",\"sheet\":{\"parameters\":{\"least\":{\"value\":3000,\"min\":0,\"max\":3500},\"add\":1},\"steps\":[{\"do\":\"filter\",\"where\":\"=[v]>least\"},{\"do\":\"formula\",\"name\":\"w\",\"formula\":\"=[v]+add\"}],\"formats\":[{\"where\":\"=[v]>4000\"}],\"count\":1,\"do\":\"nothing\",\"path\":\"/etc/passwd\",\"chart\":{\"kind\":\"kpi\",\"y\":{\"column\":\"v\",\"do\":\"sum\"}}}}"), "saved");
    CHECK(!SHEET("{\"do\":\"save\",\"name\":\"out\",\"table\":\"x\",\"sheet\":{\"tables\":{\"o\":\"/etc/passwd\"}}}") && !SHEET("{\"do\":\"save\",\"name\":\"out2\",\"table\":\"x\",\"sheet\":{\"tables\":{\"o\":{\"path\":\"a.vcol\",\"table\":\"x\"}}}}") && !SHEET("{\"do\":\"save\",\"name\":\"odd\",\"table\":\"x\",\"sheet\":{\"steps\":7,\"parameters\":[1]}}"), "saved");
    CHECK(!SHEET("{\"do\":\"save\",\"name\":\"in\",\"table\":\"x\",\"sheet\":{\"tables\":{\"o\":{\"table\":\"m\"}},\"steps\":[{\"do\":\"limit\",\"count\":1},{\"do\":\"formula\",\"name\":\"s\",\"formula\":\"=SUM(o[v])\"},{\"do\":\"select\",\"columns\":[\"s\"]}]}}"), "saved");
    static const struct { const char *ask, *want; } h[] = {
        {"{\"sheet\":\"big\"}", "\"rows\":[[4250,\"2008-10-30\",4251]],\"formats\":[{\"format\":0,\"kind\":\"rule\",\"column\":null,\"style\":null,\"rows\":[0]}],\"more\":true}"}, {"{\"sheet\":\"big\",\"count\":9,\"parameters\":{\"add\":0},\"steps\":[{\"do\":\"select\",\"columns\":[\"w\"]}],\"formats\":[]}", NULL},
        {"{\"sheet\":\"big\",\"count\":9,\"parameters\":{\"add\":0,\"new\":5},\"steps\":[{\"do\":\"formula\",\"name\":\"v\",\"formula\":\"=[w]*new\"}]}", "\"rows\":[[21250,\"2008-10-30\",4250],[16250,\"2009-02-15\",3250]]"}, {"{\"do\":\"chart\",\"sheet\":\"big\"}", "7500"}, {"{\"sheet\":\"Big\"}", NULL}, {"{\"sheet\":7}", NULL}, {"{\"sheet\":\"out\"}", NULL}, {"{\"sheet\":\"out2\"}", NULL}, {"{\"sheet\":\"odd\"}", NULL},
        {"{\"sheet\":\"in\"}", "\"rows\":[["}, {"{\"sheet\":null,\"table\":\"x\",\"count\":1}", "\"rows\":[["}, {"{\"do\":\"seek\",\"sheet\":\"big\",\"change\":\"least\",\"of\":{\"do\":\"count\"},\"goal\":99}", "\"found\":false"}, {"{\"do\":\"whatif\",\"sheet\":\"big\",\"rows\":{\"parameter\":\"add\",\"values\":[0,1]},\"of\":{\"column\":\"w\"}}", "\"cells\":[[7500],[7502]]"}
    };
    for (size_t k = 0; k < sizeof h / sizeof *h; k++) { const char *is = said(d, h[k].ask, strlen(h[k].ask)); CHECK(h[k].want ? is && strstr(is, h[k].want) : !is && *er, "%s: %.500s", h[k].ask, is ? is : "an error"); }
    {                                                                /* as an Excel file. A view may not say where it is written, nor take the place of a file */
        char x[600], z[900]; snprintf(x, sizeof x, "%s/blocks_book.xlsx", dir); for (char *c = x; *c; c++) if (*c == '\\') *c = '/';
        remove(x); const char *is; WJBuf w = {0};
#define FREE(q_) (w.n = 0, *er = 0, vcol_blocks_at(d, 0, q_, strlen(q_), &w, er, sizeof er) ? NULL : (wjb_put(&w, "", 1), (const char *)w.p))
        CHECK(!SHEET("{\"do\":\"save\",\"name\":\"bad\",\"table\":\"x\",\"sheet\":{\"to\":\"stolen.xlsx\",\"replace\":true,\"count\":1,\"formats\":[{\"where\":\"=[v]>3000\"}]}}"), "saved");
        is = FREE("{\"do\":\"excel\",\"sheet\":\"bad\"}"); CHECK(!is && strstr(er, "'to'"), "a view that names a file: %s", is ? is : "");
        snprintf(z, sizeof z, "{\"do\":\"excel\",\"sheet\":\"bad\",\"to\":\"%s\"}", x); is = FREE(z);
        CHECK(is && strstr(is, "\"rows\":5,\"columns\":2,\"formats\":[{\"format\":0,\"kind\":\"rule\",\"live\":true}]}"), "%s: %.500s", z, is ? is : "an error");
        W5In *in = NULL; uint32_t n = 0; W5Keep keep; memset(&keep, 0, sizeof keep); CHECK(w5_read_xlsx(x, NULL, &in, &n, &keep, er, sizeof er) >= 0 && n == 2 && in[0].rows == 5, "read again: %u columns", n); w5b_keep_free(&keep);
        CHECK(!FREE(z) && strstr(er, "exist"), "it is there already"); z[strlen(z) - 1] = 0; strcat(z, ",\"replace\":true}"); CHECK(FREE(z), "replaced");
        for (int g = 1; g < 3; g++) { w.n = 0; CHECK(vcol_blocks_at(d, g, z, strlen(z), &w, er, sizeof er) && *er && !w.n, "forbidden: %d", g); }
        static const char *const no[] = {"\"start\":1", "\"formats\":[{}]", "\"formats\":[{\"kind\":\"bar\"}]", "\"table\":\"none\""}; remove(x);
        for (size_t k = 0; k < 4; k++) { snprintf(z, sizeof z, "{\"do\":\"excel\",%s,\"to\":\"%s\",%s}", k == 3 ? "\"count\":1" : "\"table\":\"x\"", x, no[k]); CHECK(!FREE(z) && *er && vu_exists(x) != 1, "%s", z); }
        CHECK(!SHEET("{\"do\":\"drop\",\"name\":\"bad\"}"), "dropped"); free(w.p);
#undef FREE
    }
    CHECK(!SHEET("{\"do\":\"drop\",\"name\":\"big\"}") && !said(d, h[0].ask, strlen(h[0].ask)) && strstr(er, "no sheet"), "dropped"); free(o.p);
    CHECK(!vdb_begin(d, 1, er, sizeof er), "begin"); { const char *a = "{\"do\":\"seek\"," SMALL "\"change\":\"a\",\"parameters\":{\"a\":1},\"of\":{\"formula\":\"=a*2\"},\"goal\":5}"; CHECK(said(d, a, strlen(a)), "within a transaction of the caller"); } CHECK(!vdb_rollback(d, NULL, er, sizeof er), "which goes on after it");
}
static void formulas(Vdb *d) {                                        /* lists, LAMBDA and what came with them: the names t and d are lent to them */
    run_all(d, "ALTER TABLE t RENAME TO t_was; CREATE TABLE t (x bigint, g text, n double precision); INSERT INTO t VALUES (3, 'b', 1.5), (1, 'a', NULL), (2, 'b', 2.5), (5, 'a', 3.5), (4, 'c', 4.5);"
               "CREATE TABLE d (region text, amt bigint, day date, ok boolean); INSERT INTO d VALUES ('East', 10, '2024-10-04', true), ('West', 20, '2024-10-05', false), ('East', NULL, '2024-11-04', true), ('North', 40, '2024-12-05', true), ('West', 50, '2024-12-06', false), ('East', 60, '2025-01-12', false)");
    for (size_t k = 0; k < sizeof block_formulas / sizeof *block_formulas; k++) { const char *is = said(d, block_formulas[k].ask, strlen(block_formulas[k].ask)); CHECK(block_formulas[k].want ? is && alike(is, block_formulas[k].want) : !is && *er, "%.300s: %.300s, not %.300s", block_formulas[k].ask, is ? is : er, block_formulas[k].want ? block_formulas[k].want : "an error"); }
    run_all(d, "DROP TABLE t; DROP TABLE d; ALTER TABLE t_was RENAME TO t");
}
static void frontend(Vdb *d) {
    run_all(d, block_rows);
    run_all(d, "CREATE TABLE r (region text, boss text); INSERT INTO r VALUES ('north', 'Ann'), ('South', 'Bob'), ('north', 'Cid');"
               "CREATE TABLE small (id bigint, region text, amt double precision, d date, s text, ts timestamp); INSERT INTO small VALUES (1, 'North', 10.5, '2026-01-05', 'a', '2026-01-05 10:00:00'), (2, 'south', NULL, '2026-02-05', 'b', '2026-01-06 10:00:00'), (3, 'north', 7, '2026-02-07', NULL, '2026-01-07 10:00:00'), (4, 'West', 20, NULL, 'a%', '2026-01-08 10:00:00');"
               "CREATE TABLE x (v bigint, t date); INSERT INTO x VALUES (-10000, '2008-01-01'), (2750, '2008-03-01'), (4250, '2008-10-30'), (3250, '2009-02-15'), (2750, '2009-04-01'); CREATE TABLE m (v bigint); INSERT INTO m VALUES (-120000), (39000), (30000), (21000), (37000), (46000);"
               "CREATE TABLE f (y bigint, x bigint); INSERT INTO f VALUES (6, 20), (7, 28), (9, 31), (15, 38), (21, 40)");
    for (size_t k = 0; k < sizeof blocks / sizeof *blocks; k++) { const char *is = said(d, blocks[k].ask, strlen(blocks[k].ask)); CHECK(blocks[k].want ? is && alike(is, blocks[k].want) : !is && *er, "%.300s: %.300s, not %.300s", blocks[k].ask, is ? is : "an error", blocks[k].want ? blocks[k].want : "an error"); }
    /* every function of the catalogue is known to SQL */
    static char q[70000]; const char *all = said(d, "{\"do\":\"catalog\"}", 16); CHECK(all, "the catalogue"); char *cat = all ? strdup(all) : NULL; uint32_t many = 0;
    WJDoc j; wj_init(&j); const int64_t top = cat ? wj_parse(&j, (const uint8_t *)cat, strlen(cat)) : -1, l = top < 0 ? -1 : member(&j, top, "functions"); CHECK(l >= 0 && j.node[l].n > 600, "its functions");
    for (int64_t p = l + 1; l >= 0 && many < j.node[l].n; p = (int64_t)wj_next(&j, (uint64_t)p), many++) for (int full = 0; full < 2; full++) {
        const int64_t nm = member(&j, p, "name"), a = member(&j, p, "args"); char f[600]; int n = snprintf(f, sizeof f, "%.*s(", (int)j.node[nm].v.s.b, (const char *)j.text + j.node[nm].v.s.a); uint32_t z = 0;
        if (!strcmp(f, "LET(") || !strcmp(f, "LAMBDA(") || !strcmp(f, "ISOMITTED(")) continue;      /* they take names */
        for (int64_t x = a + 1; z < j.node[a].n; x = (int64_t)wj_next(&j, (uint64_t)x), z++) {
            const int64_t t = member(&j, x, "type"); const char *ty = (const char *)j.text + j.node[t].v.s.a; if (!full && member(&j, x, "optional") >= 0) break;
            n += snprintf(f + n, sizeof f - (size_t)n, "%s%s", z ? "," : "", *ty == 'n' ? "2" : *ty == 't' ? "\\\"abc\\\"" : !strncmp(ty, "list", 4) ? "[amt]" : *ty == 'f' ? "LAMBDA(a,a)" : *ty == 'l' ? "TRUE" : !strncmp(ty, "datet", 5) ? "[ts]" : *ty == 'd' ? "[d]" : *ty == 'o' ? "{1,2;3,4}" : *ty == 'a' ? "3" : "[amt]");
        }
        snprintf(q, sizeof q, "{\"table\":\"small\",\"steps\":[{\"do\":\"formula\",\"name\":\"z\",\"formula\":\"=%s)\"}]}", f); const char *is = said(d, q, strlen(q));
        CHECK(is || strstr(er, "several values") || strstr(er, "name of a table") || strstr(er, "the kind is") || strstr(er, "files can be written"), "%s): %s", f, er);
    }
    wj_free(&j); free(cat);
    /* texts that try to leave their quotes, and names that are none */
    static const char *const evil[] = {"'; DROP TABLE r; --", "\\\"", "' OR '1'='1", "\\u0000", "\\\\'", "$1", "\\\"; SELECT 1 --", "%s%n", "]", "{", "\\n"};
    static const char *const place[] = {"{\"table\":\"small\",\"steps\":[{\"do\":\"filter\",\"where\":{\"column\":\"region\",\"is\":\"%s\",\"value\":\"%s\"}}]}", "{\"table\":\"small\",\"steps\":[{\"do\":\"formula\",\"name\":\"%s\",\"formula\":\"=[amt]\"},{\"do\":\"formula\",\"name\":\"b\",\"formula\":\"=\\\"%s\\\"\"}]}", "{\"table\":\"small\",\"steps\":[{\"do\":\"rename\",\"names\":{\"region\":\"%s\"}},{\"do\":\"replace\",\"old\":\"a\",\"new\":\"%s\"}]}", "{\"table\":\"%s\",\"steps\":[{\"do\":\"split\",\"column\":\"region\",\"by\":\"%s\",\"into\":[\"a\"]}]}"};
    static const char *const is_[] = {"equals", "contains", "matches", "begins", "greater", "regex"};
    for (int k = 0; k < 11; k++) { for (int p = 0; p < 4; p++) { snprintf(q, sizeof q, place[p], p ? evil[k] : is_[k % 6], evil[k]); (void)said(d, q, strlen(q)); } for (int z = 0; z < 6; z++) { snprintf(q, sizeof q, place[0], is_[z], evil[k]); const char *a = said(d, q, strlen(q)); CHECK(a || z == 5 || k == 3, "%s: %s", q, er); CHECK(!a || strstr(a, "\"rows\":[]") || k == 9 || z == 4 || z == 5 || (z == 2 && k == 1), "%s finds %.200s", q, a); } }
    CHECK(!strcmp(ask(d, "SELECT count(*) FROM r"), "3"), "nothing was changed");
    CHECK(!said(d, "{\"table\":\"small\",\"tables\":{\"o\":\"/etc/passwd\"},\"steps\":[{\"do\":\"formula\",\"name\":\"a\",\"formula\":\"=SUM(o[a])\"}]}", 107) && strstr(er, "may not be named"), "no other files");
    { int n = snprintf(q, sizeof q, "{\"table\":\"small\",\"steps\":[{\"do\":\"formula\",\"name\":\"a\",\"formula\":\"="); const int at = n; for (int k = 0; k < 30000; k++) q[n++] = '('; snprintf(q + n, sizeof q - (size_t)n, "1\"}]}"); CHECK(!said(d, q, strlen(q)) && strstr(er, "too deep"), "deep"); for (int k = 0; k < 30000; k++) q[at + k] = '-'; CHECK(!said(d, q, strlen(q)) && strstr(er, "too deep"), "deep signs"); n = at; for (int k = 0; k < 14000; k++) n += snprintf(q + n, sizeof q - (size_t)n, "1+"); snprintf(q + n, sizeof q - (size_t)n, "1\"}]}"); const char *a = said(d, q, strlen(q)); CHECK(!a && strstr(er, "too deep"), "a long sum");
      static const char *const grow[] = {"LET(a,[amt]", ",%c,%c+%c"}; n = at; n += snprintf(q + n, 100, "%s", grow[0]); for (char k = 'b'; k <= 'z'; k++) n += snprintf(q + n, 40, grow[1], k, k - 1, k - 1); snprintf(q + n, 40, ",z)\"}]}"); CHECK(!said(d, q, strlen(q)) && strstr(er, "too large"), "names that grow");
      n = at; for (int k = 0; k < 60; k++) n += snprintf(q + n, 40, "N(ISNUMBER("); n += snprintf(q + n, 40, "[amt]"); for (int k = 0; k < 60; k++) n += snprintf(q + n, 40, "))"); snprintf(q + n, 40, "\"}]}"); a = said(d, q, strlen(q)); CHECK(a || *er, "calls that grow");
      n = at; n += snprintf(q + n, 40, "1"); for (int k = 0; k < 300; k++) n += snprintf(q + n, 40, "+1"); snprintf(q + n, 40, "\"}]}"); a = said(d, q, strlen(q)); CHECK(a && strstr(a, ",301]"), "a sum of 301"); }
    /* damaged questions: any answer or a reason */
    uint64_t went = 0, turns = 0;
    for (size_t k = 0; k < sizeof blocks / sizeof *blocks; k++) for (int turn = 0; turn < 12; turn++) {
        size_t n = strlen(blocks[k].ask); if (n >= sizeof q - 8) continue; memcpy(q, blocks[k].ask, n + 1); static const char bits[] = "[]{}()\"',;:=<>&+-*/^%@#!.0123456789abcxyzTRUE \\";
        for (int z = 0; z <= turn % 3; z++) { const size_t at = rng() % n; if (turn % 4 == 3) { memmove(q + at, q + at + 1, n - at); n--; } else q[at] = bits[rng() % (sizeof bits - 1)]; }
        const char *a = said(d, q, n); turns++; went += a != NULL; if (!a) CHECK(*er, "no reason for %s", q);
    }
    CHECK(went && went < turns, "%llu of %llu", (unsigned long long)went, (unsigned long long)turns);
}
static uint64_t digest(Vdb *d, const char *sql, uint64_t *rows) {      /* of the whole answer, in its order */
    VdbResult *r = NULL; uint64_t h = 1469598103934665603ull; *rows = 0;
    if (vdb_query(d, sql, NULL, 0, &r, er, sizeof er)) { CHECK(0, "%s", sql); return 0; }
    *rows = vdb_result_rows(r);
    for (uint64_t k = 0; k < *rows; k++) for (uint32_t c = 0; c < vdb_result_cols(r); c++) { const VdbCell *x = vdb_result_cell(r, k, c); h = (h ^ (uint64_t)x->type) * 1099511628211ull; for (uint64_t z = 0; z < x->n; z++) h = (h ^ (uint8_t)x->p[z]) * 1099511628211ull; }
    vdb_result_free(r);
    return h;
}
#define N 70000u
static uint64_t seed = 88172645463325252ull;
static uint64_t rng(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static void name(W5In *c, const char *t) { c->name = (const uint8_t *)t; c->name_len = (uint32_t)strlen(t); c->rows = N; }
static int make(const char *to) {                                     /* id, g: 0 .. 99, x, s */
    int64_t *id = malloc(N * 8), *g = malloc(N * 8); double *x = malloc(N * 8); uint8_t *ok = malloc(N), *s = malloc(N * 16); uint64_t *e = malloc(N * 8), n = 0;
    for (uint32_t k = 0; k < N; k++) { id[k] = k; g[k] = (int64_t)(rng() % 100); x[k] = (double)(int64_t)(rng() % 2001) / 4 - 250; ok[k] = rng() % 10 != 0; if (ok[k]) n += (uint64_t)sprintf((char *)s + n, "%s %u", rng() % 2 ? "North" : "south", (unsigned)(rng() % 500)); e[k] = n; }
    W5In in[4]; memset(in, 0, sizeof in);
    name(&in[0], "id"); in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = id;
    name(&in[1], "g"); in[1].kind = W5I_NUMBERS; in[1].nk = 'i'; in[1].nw = 8; in[1].values = g;
    name(&in[2], "x"); in[2].kind = W5I_NUMBERS; in[2].nk = 'f'; in[2].nw = 8; in[2].values = x;
    name(&in[3], "s"); in[3].kind = W5I_TEXT; in[3].bytes = s; in[3].ends = e; in[3].valid = ok;
    W5Write w; w5_write_defaults(&w);
    const int rc = w5_write(to, in, 4, &w, er, sizeof er);
    free(id); free(g); free(x); free(ok); free(s); free(e);
    return rc;
}
static int there(const char *p, const char *more) { char t[600]; snprintf(t, sizeof t, "%s%s", p, more); FILE *f = fopen(t, "rb"); if (f) fclose(f); return f != NULL; }
/* the short way and the one with all rows in memory (a subquery takes it) must give the same */
static void both(Vdb *d, Vdb *p, const char *tail, const char *cols) {
    char a[900], b[900]; uint64_t n, m, k;
    snprintf(a, sizeof a, "SELECT %s FROM t %s", cols, tail); snprintf(b, sizeof b, "SELECT %s FROM (SELECT * FROM t OFFSET 0) q %s", cols, tail);
    const uint64_t x = digest(d, a, &n), y = digest(d, b, &m), z = digest(p, a, &k);
    CHECK(x == y && n == m, "%s: %llu rows, %llu the long way", a, (unsigned long long)n, (unsigned long long)m);
    CHECK(x == z && n == k, "%s: %llu rows, %llu in the plain file", a, (unsigned long long)n, (unsigned long long)k);
}
int main(int argc, char **argv) { setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(dir, sizeof dir, "%s", argc > 1 ? argv[1] : ".");
    if (!getenv("VCOL_CONFIG_DIR")) {                                 /* what is approved here is nothing for the account */
#ifdef _WIN32
        static char c[1100]; char whole[1024]; snprintf(c, sizeof c, "VCOL_CONFIG_DIR=%s", _fullpath(whole, dir, sizeof whole) ? whole : dir); _putenv(c);
#else
        char *whole = realpath(dir, NULL); setenv("VCOL_CONFIG_DIR", whole ? whole : dir, 1); free(whole);
#endif
    }
    static const char *const files[] = {"t.vcol", "db.vcol", "other.vcol", "shop.sales.vcol"};
    static const char *const beside[] = {"", ".lock", ".readers", ".db", ".wal"};
    { char q[500]; snprintf(q, sizeof q, "%s/blocks_db.qvcol", dir); co_gone(q); }
    for (int k = 0; k < 4; k++) { snprintf(path[k], sizeof path[k], "%s/blocks_%s", dir, files[k]); for (int z = 0; z < 5; z++) { char t[2200]; snprintf(t, sizeof t, "%s%s", path[k], beside[z]); remove(t); } }
    snprintf(path[0], sizeof path[0], "%s/t.vcol", dir); remove(path[0]);
    Vdb *d = NULL, *p = NULL; VdbOpt o; memset(&o, 0, sizeof o); char t[900];
    CHECK(!make(path[0]) && !make(path[3]), "written");
    seed = 88172645463325252ull;
    CHECK(!vu_copy(path[0], path[1], VU_CREATE, er, sizeof er) && !vdb_init(path[1], "main", er, sizeof er), "a database of a copy");
    CHECK(!vdb_open(path[1], &o, &d, er, sizeof er) && !vdb_rename(d, "blocks_db", "t", er, sizeof er), "the database");
    if (failed) return 1;
    for (size_t k = 0; k < sizeof fns / sizeof *fns; k++) {
        snprintf(t, sizeof t, "SELECT (%s)::text", fns[k].e);
        const char *is = ask(d, t);
        CHECK(fns[k].want ? !strcmp(is, fns[k].want) : *is == '!', "%s: '%s', not '%s'", fns[k].e, is, fns[k].want ? fns[k].want : "an error");
    }
    { static char q[9000]; for (size_t k = 0; k < sizeof types / sizeof *types; k++) {
        snprintf(q, sizeof q, "SELECT (%s)::text", types[k].e); const char *is = ask(d, q);
        CHECK(types[k].want ? alike(is, types[k].want) : *is == '!', "%.200s: '%s', not '%s'", types[k].e, is, types[k].want ? types[k].want : "an error");
    } }
    for (size_t k = 0; k < sizeof medias / sizeof *medias; k++) {
        char q[1200]; snprintf(q, sizeof q, "SELECT (%s)::text", medias[k].e); const char *is = ask(d, q);
        CHECK(medias[k].want ? alike(is, medias[k].want) : *is == '!', "%s: '%s', not '%s'", medias[k].e, is, medias[k].want ? medias[k].want : "an error");
    }
    { static char q[9000]; for (size_t k = 0; k < sizeof maths / sizeof *maths; k++) {
        snprintf(q, sizeof q, "SELECT (%s)::text", maths[k].e); const char *is = ask(d, q);
        CHECK(maths[k].want ? alike(is, maths[k].want) : *is == '!', "%.200s: '%s', not '%s'", maths[k].e, is, maths[k].want ? maths[k].want : "an error");
    } }
    damaged(d);
    formulas(d);
    frontend(d);
    wishes(d);
    /* a plain file: read like a database, never changed, and nothing stands beside it afterwards */
    CHECK(!vdb_open(path[0], &o, &p, er, sizeof er), "a plain file is opened");
    if (!p) return 1;
    CHECK(!strcmp(ask(p, "SELECT count(*) FROM t"), "70000") && !strcmp(ask(p, "SELECT count(*) FROM main.t"), "70000"), "its rows");
    static const char *const no[] = {"INSERT INTO t (id) VALUES (1)", "UPDATE t SET id = 1", "DELETE FROM t", "CREATE TABLE u (a int)", "DROP TABLE t", "ALTER TABLE t RENAME TO u", "CREATE DATABASE x"};
    for (int k = 0; k < 7; k++) { VdbResult *r = NULL; const int rc = vdb_exec(p, no[k], NULL, 0, NULL, &r, er, sizeof er); CHECK(rc == VU_E_PERM && strstr(er, "vcol init"), "%s: %d", no[k], rc); vdb_result_free(r); }
    CHECK(vdb_begin(p, 1, er, sizeof er) == VU_E_PERM, "nobody writes"); CHECK(!vdb_begin(p, 0, er, sizeof er), "begin");
    CHECK(!strcmp(ask(p, "SELECT max(id) FROM t"), "69999"), "in a transaction"); CHECK(!vdb_rollback(p, NULL, er, sizeof er), "rollback");
    CHECK(!there(path[0], ".readers") && !there(path[0], ".db") && !there(path[0], ".wal"), "nothing beside it");
    Vdb *s = NULL;
    CHECK(!vdb_open(path[3], &o, &s, er, sizeof er) && !strcmp(ask(s, "SELECT count(*) FROM main.\"blocks_shop.sales\""), "70000"), "a name with a dot"); vdb_close(s, er, sizeof er);
    /* groups, the first rows, and rows from the middle, without all of them in memory */
    static const char *const cols[] = {"count(*), sum(x), min(s), max(s), avg(g)", "g, count(*), sum(x), min(s), max(s)", "s, count(*), string_agg(id::text, ',' ORDER BY id DESC)", "g % 7, median(x), mode() WITHIN GROUP (ORDER BY s), count(DISTINCT s), min(upper(s)) FILTER (WHERE x > 0)", "id, s, x", "upper(s), x * 2"};
    static const char *const tails[][5] = {{"", "WHERE x > 100", "WHERE id < 0", "WHERE s LIKE 'N%'", "HAVING count(*) > 5"}, {"GROUP BY g", "WHERE s IS NULL GROUP BY g", "GROUP BY g HAVING sum(x) > 0 ORDER BY 2 DESC, 1 LIMIT 7 OFFSET 3", "GROUP BY ROLLUP (g)", "WHERE id < 0 GROUP BY g"},
        {"GROUP BY s", "WHERE g = 5 GROUP BY s ORDER BY s DESC", "GROUP BY s LIMIT 5", "WHERE id < 0 GROUP BY s", "GROUP BY s ORDER BY count(*), s LIMIT 9"}, {"GROUP BY g % 7", "WHERE x < -200 GROUP BY g % 7", "GROUP BY g % 7 ORDER BY 1 LIMIT 2", "GROUP BY g % 7 ORDER BY 2 DESC, 1", "WHERE id < 0 GROUP BY g % 7"},
        {"ORDER BY x LIMIT 20", "ORDER BY s DESC NULLS LAST, id DESC LIMIT 100 OFFSET 30000", "WHERE g < 50 ORDER BY upper(s), x LIMIT 10 OFFSET 69990", "LIMIT 5 OFFSET 69997", "WHERE x > 0 LIMIT 50 OFFSET 20000"}, {"ORDER BY x + g, id LIMIT 3", "ORDER BY s LIMIT 60000", "ORDER BY g LIMIT 0", "OFFSET 69000", "WHERE id > 60000 LIMIT 5 OFFSET 9000"}};
    for (int k = 0; k < 6; k++) for (int z = 0; z < 5; z++) both(d, p, tails[k][z], cols[k]);
    vdb_limits(d, 24u << 20, NULL);                                   /* all rows would need more */
    CHECK(!strcmp(ask(d, "SELECT count(*) FROM (SELECT * FROM t OFFSET 0) q"), "!the command needs more memory than it may use"), "the limit is small enough");
    CHECK(!strcmp(ask(d, "SELECT count(*) FROM (SELECT g, count(*), sum(x + id) FROM t GROUP BY g) q"), "100"), "groups in little memory");
    CHECK(!strcmp(ask(d, "SELECT id FROM t ORDER BY id DESC LIMIT 10"), "69999"), "the first rows in little memory");
    {                                                                 /* what a frontend asks reads the table by the piece too. "" stands for the filter and the formula */
#define FEW "\"steps\":[{\"do\":\"formula\",\"name\":\"y\",\"formula\":\"=ROUND([x]*2,1)\"},{\"do\":\"filter\",\"where\":{\"column\":\"y\",\"is\":\"not_blank\"}}]"
        static const char *const q[] = {"{\"do\":\"run\",\"table\":\"t\",\"start\":60000,\"count\":5,\"total\":true}", "{\"do\":\"run\",\"table\":\"t\",\"count\":5,\"total\":true," FEW "}", "{\"do\":\"values\",\"table\":\"t\",\"column\":\"g\",\"count\":5," FEW "}",
            "{\"do\":\"chart\",\"table\":\"t\"," FEW ",\"chart\":{\"kind\":\"histogram\",\"y\":\"y\"}}", "{\"do\":\"chart\",\"table\":\"t\"," FEW ",\"chart\":{\"kind\":\"kpi\",\"y\":{\"column\":\"y\",\"do\":\"sum\"}}}"};
        for (int k = 0; k < 5; k++) { const char *t = said(d, q[k], strlen(q[k])); CHECK(t && *t == '{', "a question in little memory: %d %.200s", k, er); if (!k) CHECK(t && strstr(t, "\"total\":70000"), "the total: %.200s", t); }
    }
    vdb_limits(d, 0, NULL);
    for (int k = 0; k < 2; k++) {                                     /* every 7th of 70000 points */
        const char *ask_ = k ? "{\"do\":\"chart\",\"table\":\"t\",\"chart\":{\"kind\":\"scatter\",\"x\":\"id\",\"y\":\"id\",\"limit\":10000}}" : "{\"do\":\"chart\",\"table\":\"t\",\"chart\":{\"kind\":\"scatter\",\"x\":\"id\",\"y\":\"id\",\"limit\":70000}}", *t = said(d, ask_, strlen(ask_));
        WJDoc j; wj_init(&j); const int64_t top = t ? wj_parse(&j, (const uint8_t *)t, strlen(t)) : -1, l = top < 0 ? -1 : member(&j, top, "points"); CHECK(l >= 0 && j.node[l].n == (k ? 10000u : 70000u), "points %d: %.200s", k, er); CHECK(t && strstr(t, k ? "[[0,0],[7,7],[14,14]," : "[[0,0],[1,1],[2,2],"), "which points"); wj_free(&j);
    }
    /* another file in a command */
    CHECK(!vdb_link(d, "o", path[0], er, sizeof er) && vdb_link(d, "o", path[0], er, sizeof er) == VU_E_EXISTS && vdb_link(d, "a.b", path[0], er, sizeof er) == VU_E_ARG, "vdb_link");
    CHECK(!strcmp(ask(d, "SELECT count(*) FROM t JOIN o.t q ON q.id = t.id AND q.g = t.g"), "70000"), "a join with another file");
    CHECK(!vdb_begin(d, 0, er, sizeof er) && !strcmp(ask(d, "SELECT max(id) FROM o.t"), "69999") && !vdb_commit(d, er, sizeof er) && !strcmp(ask(d, "SELECT min(id) FROM o.t"), "0"), "in transactions");
    { VdbResult *r = NULL; CHECK(vdb_exec(d, "DELETE FROM o.t", NULL, 0, NULL, &r, er, sizeof er), "another file is only read"); vdb_result_free(r); }
    CHECK(!strcmp(ask(p, "SELECT count(*) FROM t"), "70000"), "it is as it was");
    CHECK(!vdb_close(p, er, sizeof er) && !vdb_close(d, er, sizeof er), "closed");
    printf("blocks: %llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
