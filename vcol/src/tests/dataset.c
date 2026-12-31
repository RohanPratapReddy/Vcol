/* dataset.c: <name>.dvcol, summaries, inputs, sheets and pages beside a data file (utils/dataset): what is saved and what is refused, who names whom, new names, rights, damage, many writers, killed programs.
 * dataset DIR. Everything stays in that folder */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/dataset/dataset.h"
#include "../backend/utils/blocks/blocks.h"
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int vcol_safe_dataset(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen);
int vcol_config(const char *where, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
static int all, bad; static char dir[900], file[1000], side[1000], err[4000]; static WJBuf o;
static const char *str(void) { wjb_put(&o, "", 1); o.n--; return (const char *)o.p; }
#define IS(yes, ...) do { all++; if (!(yes)) { bad++; printf("NO line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n    err: %s\n    out: %.1500s\n", err, str()); } err[0] = 0; } while (0)
#define HAS(t) do { all++; if (!strstr(str(), t)) { bad++; printf("NO line %d, wanted: %s\n    out: %.2500s\n", __LINE__, t, str()); } } while (0)
#define HASNT(t) do { all++; if (strstr(str(), t)) { bad++; printf("NO line %d, not wanted: %s\n    out: %.2500s\n", __LINE__, t, str()); } } while (0)
#define NO(rc_, code, t) do { const int r_ = (rc_); all++; if (r_ != (code) || !strstr(err, t)) { bad++; printf("NO line %d: %d, wanted %d with '%s'\n    err: %s\n    out: %.900s\n", __LINE__, r_, code, t, err, str()); } err[0] = 0; } while (0)
#define OK(rc_) IS((rc_) == 0, "%s", #rc_)
static int run(Vdb *d, const char *sql) { const char *at = sql; int rc = 0; while (!rc && *at) { while (*at == ' ' || *at == ';') at++; if (!*at) break; VdbResult *r = NULL; rc = vdb_exec(d, at, NULL, 0, &at, &r, err, sizeof err); vdb_result_free(r); } return rc; }
static int ask(Vdb *d, const char *f, ...) {
    static char *q; if (!q) q = malloc(1 << 22); va_list v; va_start(v, f); vsnprintf(q, 1 << 22, f, v); va_end(v); o.n = 0; err[0] = 0; return d ? vcol_dataset_at(d, 0, q, &o, err, sizeof err) : vcol_dataset(file, q, &o, err, sizeof err);
}
static long long rev(Vdb *d) { char e[4000]; memcpy(e, err, sizeof e); const int rc = ask(d, "{\"do\":\"list\"}"); const char *p = rc ? NULL : strstr(str(), "\"revision\":"); const long long r = p ? atoll(p + 11) : -1; memcpy(err, e, sizeof e); return r; }
static int save(Vdb *d, const char *objects) { return ask(d, "{\"do\":\"save\",\"revision\":%lld,\"objects\":[%s]}", rev(d), objects); }
static uint8_t *slurp_at(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); uint8_t *b = malloc(*n + 1); if (fread(b, 1, *n, f) != *n) *n = 0; fclose(f); return b; }
/* a .dvcol lies beside the data (older folders) or in Config.vcol: these three do not care which */
static int conf(const char *p, const char *what, const char *to) { char q[3000], e[600], at[1000]; const char *n = strrchr(p, '/'); WJBuf w = {0}; snprintf(at, sizeof at, "%.*s", (int)(n - p), p); snprintf(q, sizeof q, "{\"do\":\"%s\",\"name\":\"%s\"%s%s%s}", what, n + 1, to ? ",\"to\":\"" : "", to ? to : "", to ? "\"" : ""); const int rc = vcol_config(at, q, strlen(q), &w, e, sizeof e); free(w.p); return rc; }
static uint8_t *slurp(const char *p, size_t *n) { char t[1100]; if (!access(p, F_OK)) return slurp_at(p, n); snprintf(t, sizeof t, "%s.out", p); remove(t); if (conf(p, "out", t)) return NULL; uint8_t *b = slurp_at(t, n); remove(t); return b; }
static int present(const char *p) { size_t n; uint8_t *b = slurp(p, &n); free(b); return b != NULL; }
/* nothing takes away what belongs to a data file: here the data is somewhere else for a moment */
static void gone(const char *p) {
    char v[1200], x[1210]; const char *n = strrchr(p, '.'); snprintf(v, sizeof v, "%.*s.vcol", (int)(n - p), p); snprintf(x, sizeof x, "%s-aside", v); const int is = !rename(v, x);
    remove(p); (void)conf(p, "drop", NULL); if (is) (void)rename(x, v);
}
static void spit(const char *p, const uint8_t *b, size_t n) { FILE *f = fopen(p, "wb"); if (f) { fwrite(b, 1, n, f); fclose(f); } }

#define SALES "\"table\":\"sales\""
static const char *const sample =
    "{\"number\":0,\"kind\":\"table\",\"name\":\"sales\",\"text\":{\"about\":\"One row for each sale\",\"key\":[\"id\"],\"columns\":[[\"id\",\"number\"],[\"day\",\"date\"],[\"shop\",\"number\"],[\"item\",\"text\"],[\"price\",\"number\"],[\"amount\",\"number\"]],\"look\":{\"price\":{\"places\":2,\"unit\":\" EUR\"}}}},"
    "{\"number\":0,\"kind\":\"table\",\"name\":\"shops\",\"text\":{\"key\":[\"shop\"],\"columns\":[[\"shop\",\"number\"],[\"city\",\"text\"],[\"opened\",\"date\"]],\"label\":\"=[city]\"}},"
    "{\"number\":0,\"kind\":\"link\",\"name\":\"shop of the sale\",\"text\":{\"from\":[\"sales\",\"shop\"],\"to\":[\"shops\",\"shop\"]}},"
    "{\"number\":0,\"kind\":\"summary\",\"name\":\"revenue\",\"text\":{\"title\":\"Revenue\"," SALES ",\"formula\":\"=SUM([price]*[amount])\",\"look\":{\"places\":2,\"unit\":\" EUR\"}}},"
    "{\"number\":0,\"kind\":\"input\",\"name\":\"raise\",\"text\":{\"title\":\"Raise\",\"value\":0,\"min\":0,\"max\":0.5,\"step\":0.01,\"look\":{\"percent\":true}}},"
    "{\"number\":0,\"kind\":\"sheet\",\"name\":\"Best items\",\"text\":{" SALES ",\"steps\":[{\"do\":\"group\",\"by\":[\"item\"],\"values\":[{\"summary\":4}]},{\"do\":\"sort\",\"by\":[\"-revenue\"]}]}},"
    "{\"number\":0,\"kind\":\"summary\",\"name\":\"margin\",\"text\":{" SALES ",\"formula\":\"revenue * (1 + raise) / SUM([amount])\"}},"
    "{\"number\":0,\"kind\":\"page\",\"name\":\"Overview\",\"text\":{\"choices\":[{\"id\":1,\"kind\":\"list\",\"column\":[\"shops\",\"city\"]},{\"id\":9,\"kind\":\"period\",\"column\":[\"sales\",\"day\"],\"start\":{\"value\":\"this_year\"}}],\"inputs\":[5],\"rows\":["
        "[{\"id\":2,\"width\":4,\"kind\":\"number\",\"summary\":4,\"compare\":\"before\",\"line\":\"month\",\"date\":\"day\"}],"
        "[{\"id\":3,\"width\":8,\"kind\":\"chart\"," SALES ",\"steps\":[{\"do\":\"lookup\",\"table\":\"shops\",\"on\":\"shop\",\"take\":[\"city\"]}],\"chart\":{\"kind\":\"line\",\"x\":{\"column\":\"day\",\"unit\":\"month\"},\"series\":\"city\",\"y\":{\"summary\":4}}},{\"id\":4,\"width\":4,\"kind\":\"sheet\",\"sheet\":6,\"count\":10}],"
        "[{\"id\":6,\"width\":6,\"kind\":\"cross\"," SALES ",\"down\":[\"item\"],\"across\":[{\"column\":\"day\",\"unit\":\"year\"}],\"values\":[{\"summary\":7}],\"totals\":true},{\"id\":7,\"width\":6,\"kind\":\"calculation\",\"lines\":[{\"name\":\"a\",\"summary\":4},{\"name\":\"b\",\"formula\":\"a * (1 + raise)\"}]}],"
        "[{\"id\":8,\"width\":12,\"kind\":\"whatif\",\"rows\":{\"input\":5,\"from\":0,\"to\":0.5,\"step\":0.1},\"of\":7}],"
        "[{\"id\":5,\"width\":12,\"kind\":\"text\",\"text\":\"We earned {revenue} with all shops. {{x}\",\"without\":[1]}]]}},"
    "{\"number\":0,\"kind\":\"dataset\",\"name\":\"dataset\",\"text\":{\"title\":\"Tea shops\",\"first\":8,\"pages\":[8],\"colours\":{\"shops.city\":{\"Berlin\":1,\"Lyon\":2}},\"sets\":[{\"name\":\"careful\",\"values\":{\"raise\":0.02}}]}}";
static void fresh(const char *name) {
    static const char *const more[] = {"", ".db", ".wal", ".lock", ".readers"}; char t[1100]; snprintf(file, sizeof file, "%s/%s.vcol", dir, name); snprintf(side, sizeof side, "%s/%s.dvcol", dir, name);
    for (int k = 0; k < 5; k++) { snprintf(t, sizeof t, "%s%s", file, more[k]); remove(t); } gone(side); snprintf(t, sizeof t, "%s/%s.qvcol", dir, name); gone(t);
}
static Vdb *tea(const char *name) {
    fresh(name); Vdb *d = NULL; OK(vdb_init(file, NULL, err, sizeof err)); OK(vdb_open(file, NULL, &d, err, sizeof err));
    OK(run(d, "CREATE TABLE sales (id int PRIMARY KEY, day date, shop int, item text, price double precision, amount int); CREATE TABLE shops (shop int PRIMARY KEY, city text, opened date);"
        "INSERT INTO shops VALUES (1,'Berlin','2020-01-01'),(2,'Lyon','2021-05-01'),(3,'Oslo','2022-02-02');"
        "INSERT INTO sales SELECT x, DATE '2025-01-01' + x, 1 + x % 3, 'tea ' || x % 7, 1.25 * (1 + x % 9), 1 + x % 4 FROM generate_series(1, 600) AS g(x)"));
    return d;
}

static void whole(Vdb *d) {
    OK(ask(d, "{\"do\":\"list\"}")); HAS("{\"revision\":0,\"next\":1,\"writable\":true,\"objects\":[],\"missing\":[]}"); IS(!present(side), "reading makes no file");
    OK(save(d, sample)); HAS("\"revision\":1,\"numbers\":[1,2,3,4,5,6,7,8,9],\"reported\":[]");
    OK(ask(d, "{\"do\":\"list\",\"check\":true}")); HAS("{\"number\":1,\"kind\":\"table\",\"name\":\"sales\",\"table\":\"sales\"}"); HAS("{\"number\":6,\"kind\":\"sheet\",\"name\":\"Best items\",\"table\":\"sales\"}"); HAS("{\"number\":8,\"kind\":\"page\",\"name\":\"Overview\",\"table\":null}"); HAS("\"missing\":[],\"problems\":[]");
    OK(ask(d, "{\"do\":\"get\",\"number\":4}")); HAS("{\"revision\":1,\"number\":4,\"kind\":\"summary\",\"name\":\"revenue\",\"table\":\"sales\",\"text\":{\"title\":\"Revenue\",\"table\":\"sales\",\"formula\":\"=SUM([price]*[amount])\",\"look\":{\"places\":2,\"unit\":\" EUR\"}}}");
    OK(ask(d, "{\"do\":\"uses\",\"number\":4}")); HAS("\"number\":6"); HAS("\"number\":7"); HAS("\"number\":8"); HASNT("\"number\":9"); HASNT("\"number\":5");
    OK(ask(d, "{\"do\":\"uses\",\"number\":5}")); HAS("\"number\":7"); HAS("\"number\":8"); HAS("\"number\":9"); HASNT("\"number\":6");
    OK(ask(d, "{\"do\":\"uses\",\"number\":8}")); HAS("\"uses\":[{\"number\":9,\"kind\":\"dataset\",\"name\":\"dataset\"}]");
    size_t a = 0, b = 0; uint8_t *x = slurp(side, &a); OK(save(d, "{\"number\":5,\"text\":{\"title\":\"Raise\",\"value\":0,\"min\":0,\"max\":0.5,\"step\":0.01,\"look\":{\"percent\":true}}}")); HAS("\"revision\":1,"); uint8_t *y = slurp(side, &b); IS(x && y && a == b && !memcmp(x, y, a), "nothing new is not written"); free(x); free(y);
    OK(ask(NULL, "{\"do\":\"get\",\"number\":7}")); HAS("\"name\":\"margin\"");      /* by the name of the file, while it is open */
    NO(ask(d, "{\"do\":\"save\",\"revision\":0,\"objects\":[]}"), VU_E_CONFLICT, "at revision 1, not 0"); NO(ask(d, "{\"do\":\"save\",\"objects\":[]}"), VU_E_ARG, "revision"); NO(ask(d, "{\"do\":\"get\",\"number\":77}"), VU_E_NOTFOUND, "77");
    NO(ask(d, "{\"do\":\"run\"}"), VU_E_ARG, "'page'"); NO(ask(d, "[1]"), VU_E_ARG, "JSON object"); NO(ask(d, "{\"do\":\"list\",\"chek\":true}"), VU_E_ARG, "chek"); NO(ask(d, "{\"do\":"), VU_E_ARG, "JSON");
    o.n = 0; NO(vcol_dataset_at(d, 2, "{\"do\":\"drop\",\"revision\":1,\"numbers\":[9]}", &o, err, sizeof err), VU_E_PERM, "nothing may be changed"); OK(run(d, "BEGIN")); NO(ask(d, "{\"do\":\"drop\",\"revision\":1,\"numbers\":[9]}"), VU_E_UNSUPPORTED, "transaction"); OK(run(d, "ROLLBACK"));
}
#define PAGE(b) "{\"number\":0,\"kind\":\"page\",\"name\":\"p\",\"text\":{\"rows\":[[" b "]]}}"
#define CHOICE(c) "{\"number\":0,\"kind\":\"page\",\"name\":\"p\",\"text\":{\"choices\":[" c "],\"rows\":[]}}"
#define SHEET(s) "{\"number\":0,\"kind\":\"sheet\",\"name\":\"s\",\"text\":{" SALES ",\"steps\":[" s "]}}"
#define SUMMARY(n, f) "{\"number\":0,\"kind\":\"summary\",\"name\":\"" n "\",\"text\":{" SALES ",\"formula\":\"" f "\"}}"
#define INPUT(t) "{\"number\":0,\"kind\":\"input\",\"name\":\"i\",\"text\":{" t "}}"
#define LINES(l) PAGE("{\"id\":1,\"width\":12,\"kind\":\"calculation\",\"lines\":[" l "]}")
#define CHART(c) PAGE("{\"id\":1,\"width\":12,\"kind\":\"chart\"," SALES ",\"chart\":{" c "}}")
static void refusals(Vdb *d) {
    static const struct { const char *o, *why; } no[] = {
        {SUMMARY("x", "SUM([nothing])"), "nothing"}, {SUMMARY("x", "SUM([price]"), ""}, {SUMMARY("x", "[price]"), ""}, {SUMMARY("x", "x + 1"), "names itself"}, {SUMMARY("x", "SUM(shops[shop])"), "another table"}, {SUMMARY("2x", "SUM([price])"), "can be no name"}, {SUMMARY("true", "SUM([price])"), "can be no name"},
        {SUMMARY("REVENUE", "SUM([price])"), "already"}, {SUMMARY("raise", "SUM([price])"), "already"}, {"{\"number\":0,\"kind\":\"summary\",\"name\":\"x\",\"text\":{" SALES "}}", "'formula' is missing"}, {"{\"number\":0,\"kind\":\"summary\",\"name\":\"x\",\"text\":{\"table\":\"none\",\"formula\":\"SUM([price])\"}}", "no table 'none'"},
        {INPUT("\"title\":\"a\""), "'value' is missing"}, {INPUT("\"value\":[1]"), "has to be"}, {INPUT("\"value\":3,\"max\":2"), "between"}, {INPUT("\"value\":3,\"step\":0"), "above 0"}, {INPUT("\"value\":3,\"values\":[1,2]"), "one of"}, {INPUT("\"value\":1,\"values\":[1,2],\"min\":0"), "instead"},
        {INPUT("\"value\":1,\"look\":{\"places\":16}"), "0 to 15"}, {INPUT("\"value\":1,\"look\":{\"date\":\"week\"}"), "day, month"},
        {SHEET("{\"do\":\"grop\"}"), "no step 'grop'"}, {SHEET("{\"do\":\"sort\",\"by\":[\"city\"]}"), "city"}, {SHEET("{\"do\":\"group\",\"by\":[\"item\"],\"values\":[{\"summary\":5}]}"), "no summary"}, {SHEET("{\"do\":\"group\",\"by\":[\"item\"],\"values\":[{\"summary\":99}]}"), "no summary"}, {SHEET("{\"do\":\"filter\",\"where\":{\"column\":\"item\",\"is\":\"like it\"}}"), "no condition"},
        {SHEET("{\"do\":\"lookup\",\"table\":\"nowhere\",\"on\":\"shop\"}"), "nowhere"}, {SHEET("{\"do\":\"limit\",\"count\":{\"parameter\":\"revenue\"}}"), "no input"},
        {PAGE("{\"id\":1,\"width\":5,\"kind\":\"line\"}"), "3, 4, 6"}, {PAGE("{\"id\":1,\"width\":8,\"kind\":\"line\"},{\"id\":2,\"width\":8,\"kind\":\"line\"}"), "at most 12"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"line\"},{\"id\":1,\"width\":4,\"kind\":\"line\"}"), "twice"}, {PAGE("{\"width\":4,\"kind\":\"line\"}"), "'id' is missing"},
        {PAGE("{\"id\":1,\"width\":4,\"kind\":\"hidden\"}"), "hidden"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"sheet\",\"sheet\":4}"), "no sheet"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"text\",\"text\":\"{nobody}\"}"), "nobody"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"line\",\"without\":[1]}"), "without"},
        {CHART("\"kind\":\"cake\",\"x\":\"item\",\"y\":{\"summary\":4}"), "no chart 'cake'"}, {CHART("\"kind\":\"bar\",\"x\":\"city\",\"y\":{\"summary\":4}"), "city"}, {CHART("\"kind\":\"bar\",\"y\":{\"summary\":4}"), "'x' is missing"}, {CHART("\"kind\":\"bar\",\"x\":\"item\""), "'y' is missing"},
        {PAGE("{\"id\":1,\"width\":4,\"kind\":\"cross\"," SALES ",\"down\":[\"item\"],\"across\":[\"cty\"],\"values\":[{\"summary\":4}]}"), "cty"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"number\",\"summary\":4,\"compare\":{\"column\":\"cty\",\"is\":\"blank\"}}"), "cty"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"number\",\"summary\":4,\"date\":\"cty\"}"), "cty"},
        {PAGE("{\"id\":1,\"width\":4,\"kind\":\"picture\",\"table\":\"shops\",\"column\":\"city\",\"row\":{\"shp\":1}}"), "shp"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"whatif\",\"rows\":{\"input\":5},\"of\":4}"), "'from', 'to'"}, {PAGE("{\"id\":1,\"width\":4,\"kind\":\"whatif\",\"rows\":{\"input\":5,\"from\":1,\"to\":2,\"step\":0},\"of\":4}"), "above 0"},
        {LINES("{\"name\":\"a\",\"formula\":\"b\"},{\"name\":\"b\",\"value\":1}"), "no line above"}, {LINES("{\"name\":\"a\",\"formula\":\"1\",\"value\":1}"), "one of them"}, {LINES("{\"name\":\"a\",\"value\":1},{\"name\":\"A\",\"value\":1}"), "two lines"}, {LINES("{\"name\":\"a\",\"formula\":\"revenue\"}"), "no line above"}, {LINES("{\"name\":\"a\",\"formula\":\"SUM([price])\"}"), "no columns"},
        {CHOICE("{\"id\":1,\"kind\":\"wheel\",\"column\":[\"shops\",\"city\"]}"), "no choice 'wheel'"}, {CHOICE("{\"id\":1,\"kind\":\"list\",\"column\":[\"shops\",\"cty\"]}"), "cty"}, {CHOICE("{\"id\":1,\"kind\":\"list\",\"column\":\"city\"}"), "table"}, {CHOICE("{\"id\":1,\"kind\":\"period\",\"column\":[\"sales\",\"day\"],\"start\":{\"value\":\"some_day\"}}"), "no period"}, {CHOICE("{\"id\":1,\"kind\":\"range\",\"column\":[\"sales\",\"price\"],\"start\":{}}"), "'from' or 'to'"},
        {"{\"number\":0,\"kind\":\"dataset\",\"name\":\"dataset\",\"text\":{}}", "already"}, {"{\"number\":0,\"kind\":\"pages\",\"name\":\"p\",\"text\":{}}", "no kind"}, {"{\"number\":4,\"kind\":\"input\",\"text\":{\"value\":1}}", "that stays so"}, {"{\"number\":4,\"name\":\"income\",\"text\":{}}", "rename"}, {"{\"number\":0,\"kind\":\"page\",\"text\":{}}", "'kind' and 'name'"}, {"{\"number\":0,\"kind\":\"page\",\"name\":\"q\",\"text\":[]}", "JSON object"},
        {"{\"number\":0,\"kind\":\"table\",\"name\":\"none\",\"text\":{\"columns\":[]}}", "no table 'none'"}, {"{\"number\":2,\"text\":{\"columns\":[],\"key\":[\"cty\"]}}", "cty"}, {"{\"number\":4,\"text\":{" SALES ",\"formula\":\"margin\"}}", "names itself"}, {"{\"number\":4,\"text\":{\"table\":\"shops\",\"formula\":\"COUNT([shop])\"}}", "another table"},
        {"{\"number\":9,\"text\":{\"first\":4}}", "no page"}, {"{\"number\":9,\"text\":{\"colours\":{\"shops.city\":{\"Oslo\":\"#ff0000\"}}}}", "never a colour"}, {"{\"number\":9,\"text\":{\"sets\":[{\"name\":\"x\",\"values\":{\"revenue\":1}}]}}", "no input"},
        {"{\"number\":0,\"kind\":\"link\",\"name\":\"l\",\"text\":{\"from\":[\"sales\",\"shop\"]}}", "'to' is missing"}, {"{\"number\":0,\"kind\":\"link\",\"name\":\"l\",\"text\":{\"from\":[\"sales\",\"shop\"],\"to\":[\"shops\",\"x\"]}}", "no column 'x'"}
    };
    size_t n = 0, m = 0; uint8_t *was = slurp(side, &n);
    for (size_t k = 0; k < sizeof no / sizeof *no; k++) { const int rc = save(d, no[k].o); all++; if (!rc || !strstr(err, no[k].why)) { bad++; printf("NO refusal %d (%.200s): %d, wanted '%s', got '%s' %.300s\n", (int)k, no[k].o, rc, no[k].why, err, rc ? "" : str()); } if (!rc) ask(d, "{\"do\":\"list\"}"); }
    err[0] = 0; uint8_t *now = slurp(side, &m); IS(was && now && n == m && !memcmp(was, now, n), "what is refused leaves the file alone"); free(was); free(now);
    /* right, with something in it that nobody knows */
    OK(save(d, SHEET("{\"do\":\"limit\",\"count\":5,\"cuont\":7}") "," INPUT("\"value\":2,\"colour\":\"red\""))); HAS("'cuont' is not known here"); HAS("'colour' is not known here"); HAS("\"stops\":false"); OK(ask(d, "{\"do\":\"get\",\"number\":11}")); HAS("\"colour\":\"red\"");
    NO(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[4]}", rev(d)), VU_E_CONFLICT, "summary 7 'margin'"); OK(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[10,11]}", rev(d)));
    OK(save(d, INPUT("\"value\":2"))); HAS("\"numbers\":[12]"); OK(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[12]}", rev(d)));      /* no number comes back */
    OK(save(d, PAGE("{\"id\":1,\"width\":4,\"kind\":\"clock\",\"city\":3}"))); HAS("there is no block 'clock'"); HAS("\"stops\":false"); OK(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[13]}", rev(d)));      /* of a newer version, perhaps: kept */
    /* formulas that make names of their own */
    OK(save(d, SUMMARY("own", "LET(revenue, 2, x, SUM([amount]), revenue * x) + SUM(MAP([price], LAMBDA(raise, raise * 2)))"))); OK(ask(d, "{\"do\":\"uses\",\"number\":4}")); HASNT("\"own\""); OK(ask(d, "{\"do\":\"uses\",\"number\":5}")); HASNT("\"own\"");
    OK(save(d, SUMMARY("bare", "SUM(price)"))); NO(save(d, SUMMARY("price", "SUM([amount])")), VU_E_EXISTS, "write it as [price]");
    OK(ask(d, "{\"do\":\"list\"}")); { const char *p = strstr(str(), "\"name\":\"bare\""); IS(p != NULL, "bare"); OK(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[14,15]}", rev(d))); }
    /* 8 summaries within each other, not 9 */
    static char q[8000]; int at = 0; for (int k = 0; k < 9; k++) { at += snprintf(q + at, sizeof q - (size_t)at, "%s{\"number\":0,\"kind\":\"summary\",\"name\":\"n%d\",\"text\":{" SALES ",\"formula\":\"", k ? "," : "", k); at += k ? snprintf(q + at, sizeof q - (size_t)at, "n%d + 1\"}}", k - 1) : snprintf(q + at, sizeof q - (size_t)at, "SUM([amount])\"}}"); if (k == 7) { OK(save(d, q)); OK(ask(d, "{\"do\":\"drop\",\"revision\":%lld,\"numbers\":[16,17,18,19,20,21,22,23]}", rev(d))); } }
    NO(save(d, q), VU_E_ARG, "more than 8");
}

/* the rows that the steps of a sheet give */
static char *rows(Vdb *d, int number) {
    OK(ask(d, "{\"do\":\"get\",\"number\":%d}", number)); const char *s = strstr(str(), "\"steps\":"); if (!s) return strdup(""); int deep = 0; const char *e = s + 8; int in = 0;
    for (;; e++) { if (*e == '"' && e[-1] != '\\') in = !in; if (in) continue; deep += *e == '['; if (*e == ']' && !--deep) break; }
    char *q = NULL; const char *t = strstr(str(), "\"text\":{\"table\":"), *te = t ? strchr(t + 16, '"') : NULL; if (!te || asprintf(&q, "{%.*s,\"do\":\"run\",\"count\":1000,\"steps\":%.*s}", (int)(strchr(te + 0, ',') - t - 8), t + 8, (int)(e + 1 - s - 8), s + 8) < 0) return strdup("");
    WJBuf r = {0}; const int rc = vcol_blocks_at(d, 1, q, strlen(q), &r, err, sizeof err); IS(!rc, "%s", q); wjb_put(&r, "", 1); char *back = strdup(rc ? "" : strstr((char *)r.p, "\"rows\":") ? strstr((char *)r.p, "\"rows\":") : (char *)r.p); free(r.p); free(q); return back;
}
static void renames(void) {
    Vdb *d = tea("names"); OK(save(d, sample));
    static const char *const s[] = {
        "{\"do\":\"formula\",\"name\":\"total\",\"formula\":\"[price]*[amount] + LEN(\\\"[price]\\\")\"},{\"do\":\"filter\",\"where\":{\"all\":[{\"column\":\"price\",\"is\":\"at_least\",\"value\":2},{\"formula\":\"price < 9\"}]}},{\"do\":\"sort\",\"by\":[\"-price\",\"id\"]},{\"do\":\"select\",\"columns\":[\"id\",\"price\",\"total\"]}",
        "{\"do\":\"group\",\"by\":[\"item\",{\"column\":\"day\",\"unit\":\"quarter\"}],\"values\":[{\"column\":\"price\",\"do\":\"sum\"},{\"formula\":\"SUM([price])/2\"}]},{\"do\":\"sort\",\"by\":[\"-sum of price\",\"item\",\"day\"]},{\"do\":\"formula\",\"name\":\"h\",\"formula\":\"[sum of price]*2\"}",
        "{\"do\":\"rename\",\"names\":{\"price\":\"p\"}},{\"do\":\"formula\",\"name\":\"q\",\"formula\":\"[p]+1\"},{\"do\":\"sort\",\"by\":[\"p\",\"id\"]}",
        "{\"do\":\"lookup\",\"table\":\"shops\",\"on\":\"shop\",\"take\":[\"city\",\"opened\"]},{\"do\":\"group\",\"by\":[\"city\"],\"values\":[{\"column\":\"price\",\"do\":\"max\"}]},{\"do\":\"sort\",\"by\":\"city\"}",
        "{\"do\":\"group\",\"by\":[\"item\"],\"values\":[{\"column\":\"amount\",\"do\":\"sum\",\"name\":\"price\"}]},{\"do\":\"sort\",\"by\":[\"price\",\"item\"]},{\"do\":\"formula\",\"name\":\"z\",\"formula\":\"[price]*1\"}"
    };
    char *was[5]; int no[5]; for (int k = 0; k < 5; k++) { static char q[3000]; snprintf(q, sizeof q, "{\"number\":0,\"kind\":\"sheet\",\"name\":\"s%d\",\"text\":{" SALES ",\"steps\":[%s]}}", k, s[k]); OK(save(d, q)); no[k] = 10 + k; was[k] = rows(d, no[k]); IS(strlen(was[k]) > 60, "rows of %d: %s", k, was[k]); }
#define SAME(what) for (int k = 0; k < 5; k++) { char *now = rows(d, no[k]); IS(!strcmp(now, was[k]), "%s, sheet %d:\n    %.300s\n    %.300s", what, k, was[k], now); free(now); } OK(ask(d, "{\"do\":\"list\",\"check\":true}")); HAS("\"missing\":[],\"problems\":[]")
    NO(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"sales\",\"column\":\"price\",\"to\":\"a'b [c]\"}", rev(d)), VU_E_NOTFOUND, "new name there first"); OK(run(d, "ALTER TABLE sales RENAME COLUMN price TO \"a'b [c]\""));
    OK(ask(d, "{\"do\":\"list\",\"check\":true}")); HAS("\"column\":\"price\",\"state\":\"missing\",\"perhaps\":\"a'b [c]\""); HAS("\"stops\":true");
    OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"sales\",\"column\":\"price\",\"to\":\"a'b [c]\"}", rev(d))); HAS("{\"number\":4,\"kind\":\"summary\",\"name\":\"revenue\",\"formula\":true}"); HAS("{\"number\":1,\"kind\":\"table\",\"name\":\"sales\",\"formula\":false}"); SAME("a column");
    OK(ask(d, "{\"do\":\"get\",\"number\":4}")); HAS("SUM([a''b '[c']]*[amount])"); OK(ask(d, "{\"do\":\"get\",\"number\":10}")); HAS("LEN(\\\"[price]\\\")"); OK(ask(d, "{\"do\":\"get\",\"number\":14}")); HAS("[price]*1"); HASNT("a'b");
    /* the column of the link, of one side alone; then the table; then both back */
    OK(run(d, "ALTER TABLE sales RENAME COLUMN shop TO place")); OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"sales\",\"column\":\"shop\",\"to\":\"place\"}", rev(d))); OK(ask(d, "{\"do\":\"get\",\"number\":13}")); HAS("\"on\":[\"place\",\"shop\"]"); SAME("one side of a link");
    OK(run(d, "ALTER TABLE shops RENAME TO \"tea shops\"")); OK(ask(d, "{\"do\":\"list\"}")); HAS("\"table\":\"shops\",\"state\":\"renamed\",\"to\":\"tea shops\""); OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"shops\",\"to\":\"tea shops\"}", rev(d))); HAS("\"name\":\"tea shops\""); OK(ask(d, "{\"do\":\"get\",\"number\":9}")); HAS("\"tea shops.city\":"); SAME("a table");
    OK(run(d, "ALTER TABLE \"tea shops\" RENAME COLUMN city TO town")); OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"tea shops\",\"column\":\"city\",\"to\":\"town\"}", rev(d))); OK(ask(d, "{\"do\":\"get\",\"number\":8}")); HAS("\"column\":[\"tea shops\",\"town\"]"); HAS("\"series\":\"town\""); HAS("\"take\":[\"town\"]"); SAME("a column that a lookup brings");
    OK(run(d, "ALTER TABLE sales RENAME TO trade")); OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"table\":\"sales\",\"to\":\"trade\"}", rev(d))); SAME("the main table");
    /* an object, and everything that names it */
    OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":4,\"to\":\"income\"}", rev(d))); OK(ask(d, "{\"do\":\"get\",\"number\":7}")); HAS("\"income * (1 + raise) / SUM([amount])\""); OK(ask(d, "{\"do\":\"get\",\"number\":6}")); HAS("[\"-income\"]"); OK(ask(d, "{\"do\":\"get\",\"number\":8}")); HAS("We earned {income} with all shops. {{x}");
    OK(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":5,\"to\":\"more\"}", rev(d))); OK(ask(d, "{\"do\":\"get\",\"number\":9}")); HAS("\"values\":{\"more\":0.02}"); OK(ask(d, "{\"do\":\"get\",\"number\":8}")); HAS("a * (1 + more)"); SAME("objects");
    NO(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":5,\"to\":\"INCOME\"}", rev(d)), VU_E_EXISTS, "already"); NO(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":5,\"to\":\"a b\"}", rev(d)), VU_E_ARG, "no name"); NO(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":1,\"to\":\"x\"}", rev(d)), VU_E_ARG, "in the data first");
    OK(save(d, "{\"number\":0,\"kind\":\"summary\",\"name\":\"let\",\"text\":{\"table\":\"trade\",\"formula\":\"LET(x, 1, income + x)\"}}")); NO(ask(d, "{\"do\":\"rename\",\"revision\":%lld,\"number\":4,\"to\":\"x\"}", rev(d)), VU_E_EXISTS, "to something of its own");
    /* new columns are taken over with the next change */
    OK(run(d, "ALTER TABLE trade ADD COLUMN note text")); OK(ask(d, "{\"do\":\"list\"}")); HAS("\"missing\":[]"); OK(save(d, "{\"number\":5,\"text\":{\"value\":1}}")); OK(ask(d, "{\"do\":\"get\",\"number\":1}")); HAS("[\"note\",\"text\"]]");
    for (int k = 0; k < 5; k++) free(was[k]);
    OK(vdb_close(d, err, sizeof err));
}
static void rights(void) {
    Vdb *d = tea("rights"); OK(save(d, sample));
    OK(run(d, "CREATE USER ann PASSWORD 'secret-words'; GRANT SELECT ON sales TO ann; CREATE USER bea PASSWORD 'secret-words'; GRANT SELECT, GRANT ON sales TO bea; CREATE USER eve PASSWORD 'secret-words'; SET RIGHTS passwords"));
    OK(vdb_login(d, "ann", "secret-words", err, sizeof err)); OK(ask(d, "{\"do\":\"list\"}")); HAS("\"name\":\"revenue\""); HAS("\"name\":\"Overview\""); HASNT("shops"); HASNT("shop of the sale");
    OK(ask(d, "{\"do\":\"get\",\"number\":8}")); HAS("{\"id\":3,\"width\":8,\"kind\":\"hidden\"}"); HAS("\"id\":1,\"kind\":\"hidden\""); HAS("\"id\":2,\"width\":4,\"kind\":\"number\""); HASNT("city"); OK(ask(d, "{\"do\":\"get\",\"number\":9}")); HASNT("Berlin"); NO(ask(d, "{\"do\":\"get\",\"number\":2}"), VU_E_NOTFOUND, "no object 2");
    NO(ask(d, "{\"do\":\"drop\",\"revision\":1,\"numbers\":[6],\"anyway\":true}"), VU_E_PERM, "right"); NO(save(d, SUMMARY("mine", "SUM([price])")), VU_E_PERM, "right"); NO(ask(d, "{\"do\":\"rename\",\"revision\":1,\"number\":4,\"to\":\"x\"}"), VU_E_PERM, "right");
    OK(vdb_login(d, NULL, NULL, err, sizeof err)); OK(vdb_login(d, "bea", "secret-words", err, sizeof err)); OK(save(d, SUMMARY("mine", "SUM([price])"))); NO(save(d, "{\"number\":0,\"kind\":\"link\",\"name\":\"l\",\"text\":{\"from\":[\"sales\",\"id\"],\"to\":[\"shops\",\"shop\"]}}"), VU_E_PERM, "right"); NO(ask(d, "{\"do\":\"rename\",\"revision\":2,\"number\":4,\"to\":\"x\"}"), VU_E_PERM, "right"); IS(rev(d) == 2, "one change");
    OK(vdb_login(d, NULL, NULL, err, sizeof err)); OK(vdb_login(d, "eve", "secret-words", err, sizeof err)); { const int rc = ask(d, "{\"do\":\"list\"}"); IS(rc == VU_E_PERM || strstr(str(), "\"objects\":[]"), "eve sees nothing: %d", rc); }
    OK(vdb_login(d, NULL, NULL, err, sizeof err)); OK(vdb_close(d, err, sizeof err));
}
static void damage(void) {
    Vdb *d = tea("damage"); OK(save(d, sample)); size_t n = 0, m; uint8_t *b = slurp(side, &n), h[32]; char e[500]; IS(b && n > 3000, "a file"); if (!b) return;
    IS(vcol_safe_dataset(b, n, h, e, sizeof e) == 0, "%s", e); int seen = 0, mended = 0, tried = 0, wrong = 0; IS(b[51] == 33, "with a uid"); uint64_t pay; memcpy(&pay, b + 480, 8); { uint64_t len; memcpy(&len, b + 488, 8); pay += len; }
    for (size_t k = 0; k < pay * 8; k++) { b[k / 8] ^= (uint8_t)(1 << k % 8); seen += vcol_safe_dataset(b, n, h, e, sizeof e) < 0; b[k / 8] ^= (uint8_t)(1 << k % 8); } IS(seen == (int)pay * 8, "%d of %d bits seen", seen, (int)pay * 8);
    seen = 0; for (size_t k = 0; k < n; k++) seen += vcol_safe_dataset(b, k, h, e, sizeof e) < 0; IS(seen == (int)n, "%d of %d lengths seen", seen, (int)n);
    OK(ask(d, "{\"do\":\"get\",\"number\":8}")); char *was = strdup(str());
    for (size_t k = 256; k < n; k += 41) {                            /* one byte anywhere, also in the repair bytes: undone, and the file is whole again */
        b[k] ^= 0x5a; (gone(side), spit(side, b, n)); b[k] ^= 0x5a; tried++; const int rc = ask(d, "{\"do\":\"get\",\"number\":8}"); if (rc) { printf("byte %d of %d (%d): %s\n", (int)k, (int)n, (int)pay, err); continue; } wrong += strcmp(was, str()) != 0; uint8_t *now = slurp(side, &m); mended += now && vcol_safe_dataset(now, m, h, e, sizeof e) == 0; free(now);
    }
    IS(mended == tried && !wrong, "%d of %d repaired, %d wrong", mended, tried, wrong);
    for (size_t k = 600; k < 1700; k++) b[k] = 0;
    (gone(side), spit(side, b, n)); NO(ask(d, "{\"do\":\"list\"}"), VU_E_CORRUPT, "damage.dvcol"); NO(ask(d, "{\"do\":\"save\",\"revision\":0,\"objects\":[]}"), VU_E_CORRUPT, ""); { uint8_t *now = slurp(side, &m); IS(now && m == n && !memcmp(now, b, n), "what cannot be repaired stays as it is"); free(now); }
    OK(run(d, "SELECT count(*) FROM sales")); free(was); free(b); OK(vdb_close(d, err, sizeof err));
}
static void belongs(void) {
    Vdb *d = tea("one"); OK(save(d, sample)); size_t n = 0; uint8_t *b = slurp(side, &n); OK(vdb_close(d, err, sizeof err)); d = tea("two"); (gone(side), spit(side, b, n)); free(b);
    OK(ask(d, "{\"do\":\"list\"}")); HAS("\"other_file\":true"); NO(ask(d, "{\"do\":\"save\",\"revision\":1,\"objects\":[]}"), VU_E_UNSUPPORTED, "belongs"); OK(ask(d, "{\"do\":\"save\",\"revision\":1,\"objects\":[],\"belongs\":true}")); HAS("\"revision\":2"); OK(ask(d, "{\"do\":\"list\"}")); HASNT("other_file"); OK(vdb_close(d, err, sizeof err));
}
static void plain(void) {                                             /* a file with one table and nothing around it */
    fresh("plain"); W5In in[2]; memset(in, 0, sizeof in); int64_t a[3] = {1, 2, 3}, x[3] = {5, 6, 7}; W5Write w; w5_write_defaults(&w);
    for (int k = 0; k < 2; k++) { in[k].name = (const uint8_t *)(k ? "x" : "a"); in[k].rows = 3; in[k].name_len = 1; in[k].kind = W5I_NUMBERS; in[k].nk = 'i'; in[k].nw = 8; in[k].values = k ? x : a; } OK(w5_write(file, in, 2, &w, err, sizeof err));
    OK(ask(NULL, "{\"do\":\"list\"}")); HAS("\"revision\":0"); OK(ask(NULL, "{\"do\":\"save\",\"revision\":0,\"objects\":[{\"number\":0,\"kind\":\"table\",\"name\":\"plain\",\"text\":{\"columns\":[]}},{\"number\":0,\"kind\":\"summary\",\"name\":\"s\",\"text\":{\"table\":\"plain\",\"formula\":\"SUM([x])\"}}]}")); OK(ask(NULL, "{\"do\":\"get\",\"number\":1}")); HAS("[\"a\",\"number\"],[\"x\",\"number\"]");
    OK(ask(NULL, "{\"do\":\"list\",\"check\":true}")); HAS("\"problems\":[]"); HASNT("other_file");
}
static uint64_t r8(const uint8_t *p) { uint64_t v = 0; for (int k = 7; k >= 0; k--) v = v << 8 | p[k]; return v; }
/* copies, moves and backups take it along */
static void along(void) {
    Vdb *d = tea("from"); OK(save(d, sample)); OK(vdb_close(d, err, sizeof err)); char from[1000], s0[1000]; strcpy(from, file); strcpy(s0, side); size_t n = 0, m = 0; uint8_t *b = slurp(s0, &n), *c;
    fresh("copy"); OK(vdb_backup(from, file, err, sizeof err)); c = slurp(side, &m); { const uint64_t z = c && m == n ? r8(c + 480) + r8(c + 488) : 0; IS(z > 512 && z <= n && !memcmp(b + 512, c + 512, (size_t)z - 512) && memcmp(b + 384, c + 384, 64) && memcmp(b + 256, c + 256, 64), "a backup: the same objects, about another file"); } free(c); remove(file); NO(vdb_backup(from, file, err, sizeof err), VU_E_EXISTS, "copy.dvcol"); IS(access(file, F_OK), "nothing was copied"); gone(side);
    OK(vdb_move(from, file, err, sizeof err)); c = slurp(side, &m); IS(c && m == n && !memcmp(b, c, n), "moved"); free(c); IS(!present(s0), "and gone from there"); OK(ask(NULL, "{\"do\":\"list\"}")); HAS("\"name\":\"revenue\"");
    remove(from); fresh("plain2"); char p2[1000], s2[1000]; strcpy(p2, file); strcpy(s2, side); plain(); char pl[1000], ps[1000]; strcpy(pl, file); strcpy(ps, side);
    OK(vu_copy(pl, p2, VU_CREATE, err, sizeof err)); c = slurp(s2, &m); IS(c != NULL, "a copy of a plain file"); free(c); remove(p2); gone(s2); OK(vu_move(pl, p2, VU_CREATE, err, sizeof err)); IS(present(s2) && !present(ps), "a plain file moved"); free(b);
}
static void *writer(void *p) {                                        /* every change counts exactly once, or is refused as a conflict */
    int *made = p; char q[600], e[1000]; WJBuf w = {0};
    for (int k = 0; k < 12;) {
        w.n = 0; if (vcol_dataset(file, "{\"do\":\"list\"}", &w, e, sizeof e)) { printf("writer: %s\n", e); return NULL; } wjb_put(&w, "", 1); const long long r = atoll(strstr((char *)w.p, "\"revision\":") + 11);
        snprintf(q, sizeof q, "{\"do\":\"save\",\"revision\":%lld,\"objects\":[{\"number\":0,\"kind\":\"input\",\"name\":\"w%d_%d\",\"text\":{\"value\":%d}}]}", r, made[1], k, k); w.n = 0; const int rc = vcol_dataset(file, q, &w, e, sizeof e);
        if (!rc) { made[0]++; k++; } else if (rc != VU_E_CONFLICT && rc != VU_E_BUSY) { printf("writer: %d %s\n", rc, e); return NULL; }
    }
    free(w.p); return NULL;
}
static void many(void) {
    Vdb *d = tea("many"); OK(vdb_close(d, err, sizeof err)); pthread_t t[4]; int made[4][2]; for (int k = 0; k < 4; k++) { made[k][0] = 0; made[k][1] = k; pthread_create(&t[k], NULL, writer, made[k]); } int sum = 0; for (int k = 0; k < 4; k++) { pthread_join(t[k], NULL); sum += made[k][0]; }
    IS(sum == 48 && rev(NULL) == 48, "%d changes, revision %lld", sum, rev(NULL)); OK(ask(NULL, "{\"do\":\"list\"}")); int n = 0; for (const char *p = str(); (p = strstr(p, "\"kind\":\"input\"")); p++) n++; IS(n == 48, "%d inputs", n);
    for (int k = 0; k < 25; k++) {                                    /* a program is killed somewhere in its work: the old state or the new one */
        const long long was = rev(NULL); const pid_t c = fork(); if (!c) { int m[2] = {0, 100 + k}; writer(m); _exit(0); } usleep((useconds_t)(700 * (k + 1))); kill(c, SIGKILL); waitpid(c, NULL, 0); const long long now = rev(NULL); IS(now >= was && now <= was + 12, "killed: %lld, %lld", was, now);
    }
    OK(save(NULL, "{\"number\":0,\"kind\":\"input\",\"name\":\"after\",\"text\":{\"value\":1}}"));
}
/* {"do": "run"}: the data of a block, against what SQL says. The days are those of 2025 and 2026; periods are given, so nothing here changes with the calendar */
static double sql1(Vdb *d, const char *q) { char w[1500]; double v = -1e300; snprintf(w, sizeof w, "CREATE TABLE got_ AS SELECT CAST(%s AS double precision) AS v", q); if (run(d, w)) return v; W5Many *s = vdb_table(d, "got_", err, sizeof err); W5Val x; if (s && !w5set_values(s, 0, 0, 1, &x, err, sizeof err)) { memcpy(&v, x.data, 8); w5v_free(&x); } w5set_close(s); run(d, "DROP TABLE got_"); return v; }
static double num(const char *key) { const char *p = strstr(str(), key); return p ? atof(p + strlen(key)) : -1e299; }
#undef SAME
#define SAME(key, q) do { const double a_ = num(key); const long long n0_ = (long long)o.n; char *k_ = malloc((size_t)n0_ + 1); memcpy(k_, o.p, (size_t)n0_ + 1); const double b_ = sql1(d, q); all++; if (a_ - b_ > 1e-9 || b_ - a_ > 1e-9) { bad++; printf("NO line %d: %.17g, SQL says %.17g (%s)\n    %.900s\n", __LINE__, a_, b_, err, k_); } free(k_); err[0] = 0; } while (0)
#define RUN(...) ask(d, "{\"do\":\"run\"," __VA_ARGS__)
#define Y26 "\"9\":{\"from\":\"2026-01-01\",\"to\":\"2026-12-31\"}"
static void runs(void) {
    Vdb *d = tea("runs"); OK(save(d, sample)); const char *rev_ = "sum(price * amount)"; (void)rev_;
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{" Y26 "}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE day >= '2026-01-01')"); OK(RUN("\"page\":8,\"block\":2,\"choices\":{" Y26 "}}")); SAME("\"compare\":", "(SELECT sum(price * amount) FROM sales WHERE day < '2026-01-01')");
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales)"); OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null}}")); HAS("\"compare\":null"); HAS("no period is chosen");
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null,\"1\":[\"Berlin\",\"Oslo\"]}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales s JOIN shops t ON s.shop = t.shop WHERE city IN ('Berlin', 'Oslo'))");
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null,\"1\":[]}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales)");      /* an empty choice is no choice */
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":{\"from\":\"2025-03-01\"}}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE day >= '2025-03-01')"); OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":{\"to\":\"2025-03-01\"}}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE day <= '2025-03-01')");
    /* a row that points to nothing stays only with null */
    OK(run(d, "INSERT INTO sales VALUES (9001, '2026-02-02', 77, 'tea 1', 1000, 1), (9002, '2026-02-02', NULL, 'tea 1', 100, 1)"));
    OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null,\"1\":[\"Berlin\"]}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE shop = 1)"); OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null,\"1\":[\"Berlin\",null]}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE shop = 1 OR id > 9000)");
    OK(run(d, "DELETE FROM sales WHERE id > 9000"));
    OK(RUN("\"page\":8,\"block\":3,\"choices\":{" Y26 "}}")); HAS("{\"name\":\"Berlin\",\"values\":[128.75,"); HAS("\"name\":\"Oslo\""); OK(RUN("\"page\":8,\"block\":4,\"choices\":{" Y26 "}}")); HAS("[\"tea 3\",553.75],[\"tea 4\",542.5]");
    OK(RUN("\"page\":8,\"block\":3,\"choices\":{" Y26 "},\"marks\":[{\"block\":4,\"column\":[\"sales\",\"item\"],\"value\":\"tea 1\"}]}")); HAS("\"part\":"); 
    OK(RUN("\"page\":8,\"block\":6,\"choices\":{\"9\":null}}")); HAS("\"across\":{"); HAS("[\"2025-01-01\","); HAS("[\"2026-01-01\","); SAME("\"all\":{\"columns\":[{\"name\":\"margin\",\"type\":\"number\"}],\"rows\":[[", "(SELECT sum(price * amount) / sum(amount) FROM sales)");      /* worked out from the rows, not added up */
    OK(RUN("\"page\":8,\"block\":7,\"choices\":{\"9\":null},\"inputs\":{\"raise\":0.2}}")); SAME("{\"name\":\"b\",\"value\":", "(SELECT sum(price * amount) * 1.2 FROM sales)");
    OK(RUN("\"page\":8,\"block\":8,\"choices\":{\"9\":null}}")); SAME("\"cells\":[[", "(SELECT sum(price * amount) / sum(amount) FROM sales)"); OK(RUN("\"page\":8,\"block\":5,\"choices\":{\"9\":null,\"1\":[\"Lyon\"]}}")); SAME("\"revenue\":", "(SELECT sum(price * amount) FROM sales)");      /* "without": [1] */
    OK(RUN("\"sheet\":6,\"start\":1,\"count\":2}")); HAS("\"more\":true"); HAS("\"total\":7");
    NO(RUN("\"page\":8,\"block\":7,\"inputs\":{\"raise\":2}}"), VU_E_ARG, "'min' and 'max'"); NO(RUN("\"page\":8,\"block\":7,\"inputs\":{\"rise\":0.1}}"), VU_E_ARG, "not there"); NO(RUN("\"page\":8,\"block\":7,\"inputs\":{\"raise\":\"a\"}}"), VU_E_ARG, "a number");
    NO(RUN("\"page\":8,\"block\":77}"), VU_E_NOTFOUND, "77"); NO(RUN("\"page\":4,\"block\":2}"), VU_E_NOTFOUND, ""); NO(RUN("\"page\":8,\"block\":2,\"choices\":{\"44\":[1]}}"), VU_E_ARG, "does not have"); NO(RUN("\"page\":8,\"block\":2,\"choices\":{\"1\":7}}"), VU_E_ARG, ""); NO(RUN("\"page\":8}"), VU_E_ARG, "block");
    /* a choice that no link leads to says so; two ways of one length, too */
    OK(run(d, "CREATE TABLE alone (x int, t text); INSERT INTO alone VALUES (1, 'a')")); OK(save(d, "{\"number\":0,\"kind\":\"page\",\"name\":\"q\",\"text\":{\"choices\":[{\"id\":1,\"kind\":\"list\",\"column\":[\"alone\",\"t\"]},{\"id\":2,\"kind\":\"range\",\"column\":[\"sales\",\"price\"]},{\"id\":3,\"kind\":\"search\",\"column\":[\"sales\",\"item\"]}],\"rows\":[[{\"id\":4,\"width\":4,\"kind\":\"number\",\"summary\":4}]]}}"));
    OK(RUN("\"page\":10,\"block\":4,\"choices\":{\"1\":[\"a\"]}}")); HAS("\"not_reached\":[{\"choice\":\"1\""); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales)"); OK(RUN("\"page\":10,\"block\":4,\"choices\":{\"2\":{\"from\":2,\"to\":5},\"3\":\"a 3\"}}")); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales WHERE price BETWEEN 2 AND 5 AND item LIKE '%a 3%')");
    OK(save(d, "{\"number\":0,\"kind\":\"link\",\"name\":\"second\",\"text\":{\"from\":[\"sales\",\"amount\"],\"to\":[\"shops\",\"shop\"]}}")); OK(RUN("\"page\":8,\"block\":2,\"choices\":{\"9\":null,\"1\":[\"Berlin\"]}}")); HAS("two ways"); SAME("\"value\":", "(SELECT sum(price * amount) FROM sales)");
    OK(run(d, "UPDATE sales SET item = 'tea ''x''], (\"1\" OR 1=1)' WHERE id = 5")); OK(RUN("\"page\":10,\"block\":4,\"choices\":{\"3\":\"'x'], (\\\"1\\\" OR\"}}")); SAME("\"value\":", "(SELECT price * amount FROM sales WHERE id = 5)");      /* a value is never a formula */
    OK(vdb_close(d, err, sizeof err));
}
static void see(void) {                                                /* for a look by hand: dataset DIR see */
    Vdb *d = tea("see"); OK(save(d, sample)); static const char *const q[] = {"\"page\":8,\"block\":2", "\"page\":8,\"block\":3", "\"page\":8,\"block\":6", "\"page\":8,\"block\":7", "\"page\":8,\"block\":8", "\"page\":8,\"block\":5", "\"sheet\":6", "\"sheet\":6,\"count\":2,\"start\":1",
        "\"page\":8,\"block\":2,\"choices\":{\"1\":[\"Berlin\"]}", "\"page\":8,\"block\":2,\"choices\":{\"1\":[]}", "\"page\":8,\"block\":2,\"choices\":{\"9\":null}", "\"page\":8,\"block\":7,\"inputs\":{\"raise\":0.2}", "\"page\":8,\"block\":7,\"inputs\":{\"raise\":2}"};
    for (size_t k = 0; k < sizeof q / sizeof *q; k++) { const int rc = ask(d, "{\"do\":\"run\",%s}", q[k]); printf("%s\n  -> %d %s\n  %.1500s\n", q[k], rc, rc ? err : "", str()); }
    OK(vdb_close(d, err, sizeof err));
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0); const char *at = argc > 1 ? argv[1] : "."; mkdir(at, 0755); { char *full = realpath(at, NULL); if (!full) return 2; snprintf(dir, sizeof dir, "%s", full); free(full); }
    if (!getenv("VCOL_CONFIG_DIR")) { static char c[1100]; snprintf(c, sizeof c, "%s/conf", dir); mkdir(c, 0700); setenv("VCOL_CONFIG_DIR", c, 1); }
    const char *only = argc > 2 ? argv[2] : NULL;
#define PART(n) if (!only || !strcmp(only, #n)) n()
    if (!only || !strcmp(only, "whole")) { Vdb *d = tea("tea"); whole(d); refusals(d); OK(vdb_close(d, err, sizeof err)); }
    PART(renames); PART(rights); PART(damage); PART(belongs); PART(plain); PART(along); PART(many); PART(runs);
    if (only && !strcmp(only, "see")) see();
    free(o.p); printf("dataset: %d checks, %d mistakes\n", all, bad); return bad != 0;
}
