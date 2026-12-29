/* excel.c: workbooks of Excel: there and back, more rows than a sheet holds, texts that are too long, files that are damaged or made to do harm. excel DIR */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static int done, bad; static char er[2000];
#define CHECK(c, ...) do { done++; if (!(c)) { bad++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" | %s\n", er); } } while (0)
static uint64_t seed = 88172645463325252ull;
static uint64_t rng(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static char at[8][1200];

/* a small archive: parts as they are or packed */
typedef struct { uint8_t b[400000]; size_t n; uint8_t dir[4000]; size_t nd; int parts; } Zip;
static Zip z;
static void u(uint8_t *p, uint64_t v, int w) { for (int k = 0; k < w; k++) p[k] = (uint8_t)(v >> 8 * k); }
static void part(const char *name, const void *t, size_t n, int pack) {
    static uint8_t out[300000]; size_t m = n; uint8_t h[46] = {'P', 'K', 3, 4, 20, 0, 0, 0, (uint8_t)(pack ? 8 : 0)}; const uint32_t crc = (uint32_t)crc32(0, (const Bytef *)t, (uInt)n), l = (uint32_t)strlen(name);
    if (pack) { z_stream s; memset(&s, 0, sizeof s); deflateInit2(&s, 9, Z_DEFLATED, -15, 8, 0); s.next_in = (Bytef *)(uintptr_t)t; s.avail_in = (uInt)n; s.next_out = out; s.avail_out = sizeof out; if (deflate(&s, Z_FINISH) != Z_STREAM_END) abort(); m = s.total_out; deflateEnd(&s); } else memcpy(out, t, n);
    uint8_t c[46] = {'P', 'K', 1, 2, 20, 0, 20, 0, 0, 0, (uint8_t)(pack ? 8 : 0)}; u(h + 14, crc, 4); u(h + 18, m, 4); u(h + 22, n, 4); u(h + 26, l, 2); u(c + 16, crc, 4); u(c + 20, m, 4); u(c + 24, n, 4); u(c + 28, l, 2); u(c + 42, z.n, 4);
    memcpy(z.dir + z.nd, c, 46); memcpy(z.dir + z.nd + 46, name, l); z.nd += 46 + l; z.parts++; memcpy(z.b + z.n, h, 30); memcpy(z.b + z.n + 30, name, l); memcpy(z.b + z.n + 30 + l, out, m); z.n += 30 + l + m;
}
static void put(const char *path, const void *p, size_t n) { FILE *f = fopen(path, "wb"); if (!f || fwrite(p, 1, n, f) != n || fclose(f)) { printf("FAIL cannot write %s\n", path); exit(1); } }
static void book(const char *path, const char *sheet, size_t n, const char *texts, const char *styles) {      /* a workbook around one sheet */
    static const char wb[] = "<?xml version=\"1.0\"?><!-- a note --><x:workbook xmlns:x=\"m\" xmlns:r=\"r\"><x:sheets><x:sheet name=\"One &amp; &#x41;\" sheetId=\"1\" r:id=\"r1\"/><x:sheet name=\"Chart\" sheetId=\"2\" r:id=\"r9\"/></x:sheets></x:workbook>",
        rel[] = "<Relationships><Relationship Id='r1' Type='http://x/worksheet' Target='/xl/worksheets/s.xml'/><Relationship Id='r2' Type='http://x/sharedStrings' Target='sub/../t.xml'/><Relationship Id='r3' Type='http://x/styles' Target='s.xml'/><Relationship Id='r9' Type='http://x/chartsheet' Target='c.xml'/></Relationships>";
    z.n = z.nd = 0; z.parts = 0; part("xl/workbook.xml", wb, sizeof wb - 1, 0); part("XL/_rels/workbook.xml.rels", rel, sizeof rel - 1, 1); part("xl/worksheets/s.xml", sheet, n, 1); if (texts) part("xl/t.xml", texts, strlen(texts), 1); if (styles) part("xl/s.xml", styles, strlen(styles), 0);
    uint8_t e[22] = {'P', 'K', 5, 6}; u(e + 8, (uint64_t)z.parts, 2); u(e + 10, (uint64_t)z.parts, 2); u(e + 12, z.nd, 4); u(e + 16, z.n, 4); memcpy(z.b + z.n, z.dir, z.nd); z.n += z.nd; memcpy(z.b + z.n, e, 22); z.n += 22; put(path, z.b, z.n);
}
static char *text_of(const char *file, const char *sheet) {          /* the rows as JSON lines */
    static char o[20000]; W5In *in = NULL; uint32_t n = 0; W5Keep keep; memset(&keep, 0, sizeof keep); W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = sheet; *er = 0; *o = 0;
    if (w5_read_xlsx(file, &how, &in, &n, &keep, er, sizeof er) < 0) { w5b_keep_free(&keep); return NULL; }
    W5Write w; w5_write_defaults(&w); remove(at[7]); const int rc = w5_write(at[7], in, n, &w, er, sizeof er); w5b_keep_free(&keep); if (rc) return NULL;
    W5Many *s = w5set_open(at[7], 2, er, sizeof er); FILE *f = tmpfile(); if (s && f && !w5_dump(s, NULL, 0, NULL, 0, -1, 1, 0, 0, f, er, sizeof er)) { rewind(f); o[fread(o, 1, sizeof o - 1, f)] = 0; } if (f) fclose(f); if (s) w5set_close(s); return o;
}
static void is(const char *sheet, const char *texts, const char *styles, const char *want) {      /* want: the rows, or ! and a part of the error */
    book(at[0], sheet, strlen(sheet), texts, styles); const char *t = text_of(at[0], NULL);
    if (*want == '!') CHECK(!t && strstr(er, want + 1), "%.200s: %.200s, not %s", sheet, t ? t : "an error", want); else CHECK(t && !strcmp(t, want), "%.300s\n  is   %s\n  want %s", sheet, t ? t : "an error", want);
}
#define SH "<worksheet><sheetData>"
#define ES "</sheetData><mergeCells/></worksheet>"
static void reading(void) {
    static const char styles[] = "<styleSheet><numFmts><numFmt numFmtId='170' formatCode='[$-409]d\\-mmm;@'/><numFmt numFmtId='171' formatCode='&quot;day&quot; 0'/><numFmt numFmtId='172' formatCode='[hh]:mm'/></numFmts><cellStyleXfs><xf numFmtId='14'/></cellStyleXfs><cellXfs><xf numFmtId='0'/><xf numFmtId='14'/><xf numFmtId='170'/><xf numFmtId='171'/><xf numFmtId='172'/><xf numFmtId='22'/></cellXfs></styleSheet>",
        texts[] = "<sst><si><t>a</t></si><si><r><t>ri</t></r><r><rPr><b/></rPr><t xml:space='preserve'>ch </t></r><rPh sb='0'><t>NO</t></rPh></si><si><t/></si><si><t>x_x000A_y &#233;&#x1F600; &amp;amp; &unknown; _x00_ _xD83D__xDE00_</t></si><si/><si><t><![CDATA[<&amp;>]]></t></si></sst>";
    is(SH "<row r='1'><c r='A1' t='s'><v>0</v></c><c r='C1' t='s'><v>1</v></c></row><row r='3'><c r='C3'><v>1.5</v></c><c r='A3'><f>1+1</f><v>2</v></c></row>" ES, texts, NULL, "{\"a\": null, \"rich\": null}\n{\"a\": 2, \"rich\": 1.5}\n");
    is(SH "<row><c t='inlineStr'><is><t>n</t></is></c><c t='str'><v>m</v></c></row><row><c><v>1</v></c><c t='b'><v>1</v></c></row><row><c><v>2</v></c><c t='b'><v>0</v></c></row><row/><row><c s='9'/></row>" ES, NULL, NULL, "{\"n\": 1, \"m\": true}\n{\"n\": 2, \"m\": false}\n");
    is(SH "<row><c t='s'><v>0</v></c><c t='s'><v>1</v></c></row><row><c t='s'><v>3</v></c><c t='s'><v>5</v></c></row><row><c t='s'><v>2</v></c><c t='s'><v>4</v></c></row>" ES, texts, NULL, "{\"a\": \"x\\n" "y é😀 &amp; &unknown; _x00_ 😀\", \"rich\": \"<&amp;>\"}\n{\"a\": \"\", \"rich\": \"\"}\n");
    is(SH "<row><c t='str'><v>d</v></c><c t='str'><v>e</v></c><c t='str'><v>f</v></c><c t='str'><v>g</v></c><c t='str'><v>h</v></c></row><row><c s='1'><v>45000</v></c><c s='2'><v>45000.5</v></c><c s='3'><v>45000</v></c><c s='4'><v>1.25</v></c><c t='d'><v>2026-01-05T10:00:00</v></c></row><row><c s='1'><v>59</v></c><c t='e'><v>#N/A</v></c><c><v>1E3</v></c><c><v>-0</v></c><c s='5'><v>61</v></c></row>" ES, NULL, styles,
        "{\"d\": \"2023-03-15\", \"e\": \"2023-03-15T12:00:00\", \"f\": 45000.0, \"g\": 1.25, \"h\": \"2026-01-05T10:00:00\"}\n{\"d\": \"1900-02-28\", \"e\": null, \"f\": 1000.0, \"g\": 0.0, \"h\": \"1900-03-01T00:00:00\"}\n");
    is(SH "<row><c t='str'><v>k</v></c><c t='str'><v>k</v></c><c t='str'><v>k_2</v></c><c/><c t='str'><v>  </v></c></row><row><c><v>1</v></c><c><v>2</v></c><c><v>3</v></c><c><v>4</v></c><c><v>5</v></c></row>" ES, NULL, NULL, "{\"k\": 1, \"k_2\": 2, \"k_2_2\": 3, \"D\": 4, \"E\": 5}\n");
    is(SH ES, NULL, NULL, "!is empty"); is(SH "<row r='2'/><row r='1'/>" ES, NULL, NULL, "!not in order"); is(SH "<row r='1048577'/>" ES, NULL, NULL, "!not in order"); is(SH "<row><c r='XFE1'><v>1</v></c></row>" ES, NULL, NULL, "!no place"); is(SH "<row><c t='s'><v>1</v></c></row>" ES, NULL, NULL, "!not there"); is(SH "<row><c t='s'><v>-1</v></c></row>" ES, texts, NULL, "!not there");
    is("<!DOCTYPE x [<!ENTITY a \"b\">]>" SH ES, NULL, NULL, "!document type"); is(SH "<row><c><v>1</v></c", NULL, NULL, "!ends in the middle");
    CHECK(!text_of(at[0], "Chart") && strstr(er, "no sheet of cells"), "a chart"); CHECK(!text_of(at[0], "9") && strstr(er, "only 'One & A', 'Chart'"), "a sheet that is not there"); WJBuf l = {0}; CHECK(!w5_xlsx_sheets(at[0], &l, er, sizeof er), "sheets"); wjb_put(&l, "", 1); CHECK(!strcmp((char *)l.p, "[{\"name\":\"One & A\",\"hidden\":false,\"cells\":true},{\"name\":\"Chart\",\"hidden\":false,\"cells\":false}]"), "%s", (char *)l.p); free(l.p);
    /* made to do harm: cells far apart, a text a thousand times larger than the file */
    static char big[250000]; int n = snprintf(big, sizeof big, SH "<row r='1'>"); for (int k = 0; k < 60; k++) n += snprintf(big + n, sizeof big - (size_t)n, "<c r='%c%c1'><v>1</v></c>", 'A' + k / 26, 'A' + k % 26); n += snprintf(big + n, sizeof big - (size_t)n, "</row><row r='1048576'>"); for (int k = 0; k < 60; k++) n += snprintf(big + n, sizeof big - (size_t)n, "<c r='%c%c1048576'><v>1</v></c>", 'A' + k / 26, 'A' + k % 26); snprintf(big + n, sizeof big - (size_t)n, "</row>" ES); is(big, NULL, NULL, "!very far apart");
    char *huge = (char *)malloc(90u << 20); memset(huge, ' ', 90u << 20); memcpy(huge, "<worksheet>", 11); static uint8_t small[200000]; z_stream s; memset(&s, 0, sizeof s); deflateInit2(&s, 9, Z_DEFLATED, -15, 8, 0); s.next_in = (Bytef *)huge; s.avail_in = 90u << 20; s.next_out = small; s.avail_out = sizeof small; CHECK(deflate(&s, Z_FINISH) == Z_STREAM_END, "packed"); deflateEnd(&s); free(huge);
    book(at[0], "", 0, NULL, NULL); { uint8_t *p = z.b; size_t k = 0; while (memcmp(p + k, "xl/worksheets/s.xml", 19)) k++; const size_t from = k - 30; size_t d = 0; while (memcmp(z.dir + d, "xl/worksheets/s.xml", 19)) d++; u(z.dir + d - 46 + 20, s.total_out, 4); u(z.dir + d - 46 + 24, 90u << 20, 4); size_t m = from; memcpy(z.b + m + 49, small, s.total_out); m += 49 + s.total_out; const size_t dir = m; memcpy(z.b + m, z.dir, z.nd); m += z.nd; uint8_t e[22] = {'P', 'K', 5, 6}; u(e + 8, 3, 2); u(e + 10, 3, 2); u(e + 12, z.nd, 4); u(e + 16, dir, 4); memcpy(z.b + m, e, 22); put(at[0], z.b, m + 22); }
    CHECK(!text_of(at[0], NULL) && strstr(er, "250 times"), "a bomb");
    CHECK(!text_of("no such file.xlsx", NULL) && *er, "no file"); put(at[0], "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1 and more than that", 27); CHECK(!text_of(at[0], NULL) && strstr(er, "password"), "an old file"); put(at[0], "a,b\n1,2\n", 8); CHECK(!text_of(at[0], NULL) && strstr(er, "not an Excel file"), "a csv file");
}
static void many_styles(void) {                                      /* 300 of them, every third a date; the first row gives the name */
    static char y[40000], a[60000]; size_t n = (size_t)sprintf(y, "<styleSheet><cellXfs>"), m = (size_t)sprintf(a, SH);
    for (int k = 0; k < 300; k++) { n += (size_t)sprintf(y + n, "<xf numFmtId='%d'>text</xf>", k % 3 ? 0 : 14); m += (size_t)sprintf(a + m, "<row r='%d'><c r='A%d' s='%d'><v>45000</v></c></row>", k + 1, k + 1, k); }
    sprintf(y + n, "</cellXfs></styleSheet>"); m += (size_t)sprintf(a + m, ES); book(at[0], a, m, NULL, y);
    const char *t = text_of(at[0], NULL); int dates = 0, numbers = 0; for (const char *q = t; q && *q; q++) { dates += !strncmp(q, "2023-03-15", 10); numbers += !strncmp(q, "45000", 5); }
    CHECK(dates == 299 + 99 && numbers == 200, "300 styles: %d dates, %d numbers, %.200s %s", dates, numbers, t ? t : "", er);
}
static void ways(const char *dir) {                                  /* tables to a workbook and back */
    Vdb *d = NULL; VdbResult *r = NULL; const char *rest = NULL; (void)dir;
    CHECK(!vdb_init(at[1], NULL, er, sizeof er) && !vdb_open(at[1], NULL, &d, er, sizeof er), "a database");
    const char *sql = "CREATE TABLE \"a/b: [long name] of more than 31 letters\" (id bigint, t text, x double precision, b boolean, d date, s timestamp, n decimal(18,2)); INSERT INTO \"a/b: [long name] of more than 31 letters\" VALUES (1, ' <a> & \"b\" ', 0.1, true, '2026-01-05', '2026-01-05 10:00:01', 12.50), (NULL, NULL, NULL, NULL, NULL, NULL, NULL), (1234567890123456789, 'x_x0041_y', -1e300, false, '1899-12-31', '1960-02-29 23:59:59', -0.01);"
        "CREATE TABLE \"a/b: [long name] of more than 31 LETTERS too\" (k bigint); INSERT INTO \"a/b: [long name] of more than 31 LETTERS too\" VALUES (7)";
    for (const char *q = sql; q && *q; q = rest) { rest = NULL; CHECK(!vdb_exec(d, q, NULL, 0, &rest, &r, er, sizeof er), "%.60s", q); vdb_result_free(r); r = NULL; }
    CHECK(!vdb_close(d, er, sizeof er), "close");
    VdbExcel o; memset(&o, 0, sizeof o); WJBuf j = {0}; remove(at[0]); CHECK(!vdb_excel_out(at[1], at[0], &o, &j, er, sizeof er), "out"); wjb_put(&j, "", 1); CHECK(strstr((char *)j.p, "\"rows\":3,\"columns\":7") != NULL, "%s", (char *)j.p); CHECK(vdb_excel_out(at[1], at[0], &o, NULL, er, sizeof er) == VU_E_EXISTS, "it is there");
    j.n = 0; CHECK(!w5_xlsx_sheets(at[0], &j, er, sizeof er), "sheets"); wjb_put(&j, "", 1); CHECK(strstr((char *)j.p, "\"a_b_ _long name_ of more than 3\"") && strstr((char *)j.p, "\"a_b_ _long name_ of more th (2)\""), "%s", (char *)j.p);
    const char *t = text_of(at[0], NULL); CHECK(t && !strcmp(t, "{\"id\": \"1\", \"t\": \" <a> & \\\"b\\\" \", \"x\": 0.1, \"b\": true, \"d\": \"2026-01-05\", \"s\": \"2026-01-05T10:00:01\", \"n\": 12.5}\n{\"id\": null, \"t\": null, \"x\": null, \"b\": null, \"d\": null, \"s\": null, \"n\": null}\n{\"id\": \"1234567890123456789\", \"t\": \"x_x0041_y\", \"x\": -1e+300, \"b\": false, \"d\": \"1899-12-31\", \"s\": \"1960-02-29T23:59:59\", \"n\": -0.01}\n"), "%s", t ? t : "an error");
    memset(&o, 0, sizeof o); o.every = 1; j.n = 0; CHECK(!vdb_excel_in(at[0], at[2], &o, &j, er, sizeof er), "every sheet"); CHECK(!vdb_open(at[2], NULL, &d, er, sizeof er), "open"); j.n = 0; CHECK(!vdb_tables(d, &j, er, sizeof er) && vdb_rows(d, "a_b_ _long name_ of more th (2)", er, sizeof er) == 1, "tables"); (void)vdb_close(d, er, sizeof er);
    CHECK(vdb_excel_in(at[0], at[2], &o, NULL, er, sizeof er) && *er, "the same tables twice"); CHECK(!vdb_open(at[2], NULL, &d, er, sizeof er) && vdb_rows(d, "a_b_ _long name_ of more th (2)", er, sizeof er) == 1, "nothing was changed"); (void)vdb_close(d, er, sizeof er);
    memset(&o, 0, sizeof o); CHECK(!vdb_excel_in(at[0], at[3], &o, NULL, er, sizeof er) && vdb_is(at[3]) != 1, "a plain file"); CHECK(vdb_excel_in(at[0], at[3], &o, NULL, er, sizeof er) == VU_E_EXISTS, "it is there");
    free(j.p);
    /* a sheet is full; a text is too long */
    enum { N = 1048575 + 1500 }; int64_t *v = (int64_t *)malloc(N * 8ull); for (int k = 0; k < N; k++) v[k] = k; W5In in[2]; memset(in, 0, sizeof in); in[0].name = (const uint8_t *)"k"; in[0].name_len = 1; in[0].rows = N; in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = v;
    W5Write w; w5_write_defaults(&w); CHECK(!w5_write(at[4], in, 1, &w, er, sizeof er), "many rows"); remove(at[0]); CHECK(!vdb_excel_out(at[4], at[0], &o, NULL, er, sizeof er), "two sheets"); free(v);
    for (int k = 0; k < 2; k++) { W5In *c = NULL; uint32_t n = 0; W5Keep keep; memset(&keep, 0, sizeof keep); W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = k ? "2" : NULL; CHECK(w5_read_xlsx(at[0], &how, &c, &n, &keep, er, sizeof er) == 1 && c[0].rows == (k ? 1500u : 1048575u), "sheet %d", k + 1); int right = n == 1; for (uint64_t q = 0; right && q < c[0].rows; q++) right = ((const int64_t *)c[0].values)[q] == (int64_t)q + (k ? 1048575 : 0); CHECK(right, "its numbers"); w5b_keep_free(&keep); }
    char *lg = (char *)malloc(40000); memset(lg, 'q', 40000); uint64_t ends[2] = {32767, 32767 + 32768}; char *two = (char *)malloc(65535); memset(two, 'q', 65535); memset(in, 0, sizeof in); in[0].name = (const uint8_t *)"t"; in[0].name_len = 1; in[0].rows = 2; in[0].kind = W5I_TEXT; in[0].bytes = (const uint8_t *)two; in[0].ends = ends;
    remove(at[4]); CHECK(!w5_write(at[4], in, 1, &w, er, sizeof er), "long texts"); o.replace = 1; CHECK(vdb_excel_out(at[4], at[0], &o, NULL, er, sizeof er) && strstr(er, "row 1 of column 't'"), "too long"); o.cut = 1; CHECK(!vdb_excel_out(at[4], at[0], &o, NULL, er, sizeof er), "cut off"); free(lg); free(two);
}
static void damaged(void) {                                          /* nothing may crash, whatever is changed; the packed parts are changed before they are packed, too */
    static const char s[] = SH "<row r='1'><c r='A1' t='s'><v>0</v></c><c r='B1' t='inlineStr'><is><t>b&lt;</t></is></c></row><row r='2'><c r='A2' s='1'><v>45000.25</v></c><c r='B2' t='b'><v>1</v></c></row><row r='3'><c r='A3' t='e'><v>#N/A</v></c><c r='B3' t='s'><v>1</v></c></row>" ES, t[] = "<sst><si><t>a</t></si><si><r><t>_x0041_&#65;</t></r></si></sst>", y[] = "<styleSheet><cellXfs><xf/><xf numFmtId='14'/></cellXfs></styleSheet>";
    static uint8_t c[8000]; int went = 0; for (int k = 0; k < 3000; k++) {
        char a[sizeof s], b[sizeof t], e[sizeof y]; memcpy(a, s, sizeof s); memcpy(b, t, sizeof t); memcpy(e, y, sizeof y); const int inside = k % 2;
        if (inside) for (uint64_t q = rng() % 3 + 1; q; q--) { char *x = rng() % 3 ? a : rng() % 2 ? b : e; const size_t m = x == a ? sizeof s - 1 : x == b ? sizeof t - 1 : sizeof y - 1; static const char odd[] = "<>/&;'\"= _x0-9.sbe\0\xff"; x[rng() % m] = odd[rng() % (sizeof odd - 1)]; }
        book(at[5], a, sizeof s - 1, b, e); if (!inside) { memcpy(c, z.b, z.n); size_t n = z.n; for (uint64_t q = rng() % 4 + 1; q; q--) c[rng() % n] = (uint8_t)rng(); if (rng() % 5 == 0) n = rng() % n; put(at[5], c, n); }
        W5In *in = NULL; uint32_t n = 0; W5Keep keep; memset(&keep, 0, sizeof keep); *er = 0; const int rc = w5_read_xlsx(at[5], NULL, &in, &n, &keep, er, sizeof er); went += rc > 0; if (rc < 0 && !*er) CHECK(0, "an error without words"); w5b_keep_free(&keep);
    }
    CHECK(went > 300 && went < 3000, "%d of 3000 could be read", went);
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 1 << 16); const char *dir = argc > 1 ? argv[1] : "."; static const char *const names[] = {"a.xlsx", "a.vcol", "b.vcol", "c.vcol", "d.vcol", "e.xlsx", "f", "g.vcol"};
    for (int k = 0; k < 8; k++) { snprintf(at[k], sizeof at[k], "%s/excel_%s", dir, names[k]); remove(at[k]); }
    reading(); many_styles(); ways(dir); damaged(); for (int k = 0; k < 8; k++) remove(at[k]);
    printf("excel: %d checks, %d failed\n", done, bad); return bad != 0;
}
