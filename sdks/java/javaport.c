/* javaport.c: the library vcoljni, compiled by pom.xml. See javaport.h. The functions stand in the order of class Native. */
#include "javaport.h"
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the numbers that the enums of Java are written with; when one of them changes here, this file does not compile */
_Static_assert(W5_OP_EQ == 0 && W5_OP_NE == 1 && W5_OP_LT == 2 && W5_OP_LE == 3 && W5_OP_GT == 4 && W5_OP_GE == 5 && W5_OP_BETWEEN == 6 && W5_OP_IS_NULL == 7 && W5_OP_IS_NOT_NULL == 8 && W5_OP_PREFIX == 9, "Filter.Op");
_Static_assert(W5SW_NEW == 0 && W5SW_APPEND == 1 && W5SW_UPSERT == 2 && W5SW_UPDATE == 3 && W5SW_DELETE == 4, "Writer.Mode");
_Static_assert(W5OP_APPEND == 1 && W5OP_UPDATE == 2 && W5OP_DELETE == 3 && W5OP_UPSERT == 4, "Change");
_Static_assert(VDB_T_NULL == 0 && VDB_T_BOOL == 1 && VDB_T_INT == 2 && VDB_T_FLOAT == 3 && VDB_T_DECIMAL == 4 && VDB_T_DATE == 5 && VDB_T_TEXT == 6 && VDB_T_BYTES == 7 && VDB_T_JSON == 8, "Cells");
_Static_assert(VGO_CREATE == 1 && VGO_READ_ONLY == 2 && VGO_NO_COMPANION == 4 && VGO_NORMAL == 8 && VGO_PURGE_NOW == 16 && VGO_KEEP_DAYS == 8, "Database.Options");
_Static_assert(VDB_DO_USE == 1 && VDB_DO_BEGIN == 2 && VDB_DO_BEGIN_NOW == 3 && VDB_DO_COMMIT == 4 && VDB_DO_ROLLBACK == 5 && VDB_DO_SAVEPOINT == 6 && VDB_DO_RELEASE == 7 && VDB_DO_WAL_ON == 8
    && VDB_DO_WAL_OFF == 9 && VDB_DO_CHECKPOINT == 10 && VDB_DO_VACUUM == 11 && VDB_DO_VERIFY == 12 && VDB_DO_STATE == 13 && VDB_DO_DATABASES == 14 && VDB_DO_TABLES == 15 && VDB_DO_CREATE_DB == 16
    && VDB_DO_RENAME_DB == 17 && VDB_DO_DROP_DB == 18 && VDB_DO_RENAME == 19 && VDB_DO_DROP == 20 && VDB_DO_FOLD == 21 && VDB_DO_BLOCK == 22 && VDB_DO_TO_PLAIN == 23, "Database");
_Static_assert(VDB_R_EACH == 0 && VDB_R_ALWAYS == 1 && VDB_R_EVERYSEC == 2 && VDB_R_NO == 3, "Keys.Sync");
_Static_assert(VU_E_ARG == -1 && VU_E_NOTFOUND == -2 && VU_E_EXISTS == -3 && VU_E_PERM == -4 && VU_E_IO == -5 && VU_E_BUSY == -6 && VU_E_FULL == -7 && VU_E_CORRUPT == -8 && VU_E_SCHEMA == -9
    && VU_E_DATA == -10 && VU_E_LIMIT == -11 && VU_E_CONFLICT == -12 && VU_E_FENCED == -13 && VU_E_UNSUPPORTED == -14 && VU_E_OTHER == -15, "VcolException.Code");
_Static_assert(VCOL_LOG_START == 1 && VCOL_LOG_STOP == 2 && VCOL_LOG_FLUSH == 3 && VCOL_LOG_LEVELS == 4 && VCOL_LOG_LIMITS == 5 && VCOL_LOG_OUTPUT == 6 && VCOL_LOG_REMOVE == 7 && VCOL_LOG_METRICS == 8
    && VCOL_LOG_END == 9 && VCOL_LOG_AUDIT_START == 20 && VCOL_LOG_AUDIT_STOP == 21 && VCOL_LOG_AUDIT_EVENT == 22 && VCOL_LOG_AUDIT_SIGN == 23 && VCOL_LOG_AUDIT_VERIFY == 24, "VcolLog");
_Static_assert(VCOL_WORK_START == 1 && VCOL_WORK_WAIT == 2 && VCOL_WORK_NEXT == 3 && VCOL_WORK_CANCEL == 4 && VCOL_WORK_STATE == 6 && VCOL_WORK_LIMITS == 7 && VCOL_WORK_DRAIN == 8 && VCOL_WORK_END == 9, "Workers");

static JavaVM *jp_vm;
static jclass jp_object, jp_error;               /* Object, VcolException; global */
static jmethodID jp_job_run, jp_job_over;        /* Workers.Job.run(), .over(long) */
static jmethodID jp_error_new, jp_batch;         /* VcolException(byte[], int, byte[]); VcolLog.Sink.batch(byte[]) */

/* ---------------------------------------------------------------- one call: its memory and its error */

typedef struct JpBlock { struct JpBlock *next; } JpBlock;
typedef struct { JNIEnv *env; JpBlock *b; W5Keep keep; int64_t rc; char err[512]; } Jp;      /* keep: what the library makes for a column */
#define JP Jp jp, *j = &jp; memset(j, 0, sizeof *j); j->env = env; (void)cls
#define E j->err, sizeof j->err
#define OK (j->rc >= 0)

static void jp_fail(Jp *j, int code, const char *fmt, ...) {
    va_list a;
    if (!OK) return;                             /* the first one counts */
    va_start(a, fmt); vsnprintf(j->err, sizeof j->err, fmt, a); va_end(a);
    j->rc = code;
}
/* functions of vcol.h say 0 or -1 and a message; the class of the error is in the message */
static void jp_w5(Jp *j, int bad) {
    if (!bad) return;
    int code = vu_classify(0, j->err);
    j->rc = code < 0 ? code : VU_E_OTHER;
}
static void *jp_get(Jp *j, uint64_t n, uint64_t each) {              /* zeroed, never NULL, with 8 bytes to spare. Goes with the call */
    JpBlock *b = each && n > (SIZE_MAX - 64) / each ? NULL : (JpBlock *)calloc(1, (size_t)(n * each) + 24);
    if (!b) (*j->env)->FatalError(j->env, "vcol: out of memory");     /* as the library does itself */
    b->next = j->b; j->b = b;
    return (uint8_t *)b + 16;
}
static jbyteArray jp_give(JNIEnv *env, const void *p, uint64_t n) {  /* NULL with an exception when Java has no memory */
    if (n > INT32_MAX - 8) { jclass c = (*env)->FindClass(env, "java/lang/OutOfMemoryError"); if (c) (*env)->ThrowNew(env, c, "vcol: too much for one array: read fewer rows at once"); return NULL; }
    jbyteArray a = (*env)->NewByteArray(env, (jsize)n);
    if (a && n) (*env)->SetByteArrayRegion(env, a, 0, (jsize)n, (const jbyte *)p);
    return a;
}
/* the end of every call: its memory goes, and an error becomes an exception. reply: what a document command says beside it, or NULL */
static void jp_end_with(Jp *j, const VgoOut *reply) {
    JNIEnv *env = j->env;
    for (JpBlock *b = j->b, *n; b; b = n) { n = b->next; free(b); }
    j->b = NULL; w5b_keep_free(&j->keep); memset(&j->keep, 0, sizeof j->keep);
    if (OK || (*env)->ExceptionCheck(env)) return;
    const char *m = j->err[0] ? j->err : "vcol error";
    jbyteArray t = jp_give(env, m, strlen(m)), r = t && reply && reply->p ? jp_give(env, reply->p, reply->n) : NULL;
    jobject e = t && !(*env)->ExceptionCheck(env) ? (*env)->NewObject(env, jp_error, jp_error_new, t, (jint)j->rc, r) : NULL;
    if (e) (*env)->Throw(env, (jthrowable)e);
}
static void jp_end(Jp *j) { jp_end_with(j, NULL); }
static int jp_thrown(Jp *j) {                                        /* Java has an exception of its own: nothing more is done */
    if (!(*j->env)->ExceptionCheck(j->env)) return 0;
    jp_fail(j, VU_E_OTHER, "an exception of Java");
    return 1;
}

/* ---------------------------------------------------------------- arguments: copies */

static uint8_t *jp_in(Jp *j, jbyteArray a, uint64_t *n) {            /* a zero behind it that n does not count. NULL for null */
    *n = 0;
    if (!a) return NULL;
    jsize l = (*j->env)->GetArrayLength(j->env, a);
    uint8_t *p = (uint8_t *)jp_get(j, (uint64_t)l, 1);
    if (l) (*j->env)->GetByteArrayRegion(j->env, a, 0, l, (jbyte *)p);
    *n = (uint64_t)l;
    return p;
}
static const char *jp_text(Jp *j, jbyteArray a) {
    uint64_t n; const char *s = (const char *)jp_in(j, a, &n);
    if (s && strlen(s) != n) jp_fail(j, VU_E_ARG, "a text with a zero byte");
    return s;
}
static const char *jp_must(Jp *j, jbyteArray a) { const char *s = jp_text(j, a); if (!s) jp_fail(j, VU_E_ARG, "a text is missing"); return s ? s : ""; }
static uint64_t jp_len(const char *s) { return s ? strlen(s) : UINT64_MAX; }           /* as goport.h has it for NULL */
static const uint8_t *jp_secret(Jp *j, jbyteArray a) { uint64_t n; const uint8_t *s = jp_in(j, a, &n); if (!s || n != 32) jp_fail(j, VU_E_ARG, "a secret is 32 bytes"); return s; }
static uint32_t *jp_ints(Jp *j, jintArray a, uint64_t *n) {
    *n = a ? (uint64_t)(*j->env)->GetArrayLength(j->env, a) : 0;
    uint32_t *p = (uint32_t *)jp_get(j, *n, 4);
    if (*n) (*j->env)->GetIntArrayRegion(j->env, a, 0, (jsize)*n, (jint *)p);
    return p;
}
static uint64_t *jp_longs(Jp *j, jlongArray a, uint64_t *n) {
    *n = a ? (uint64_t)(*j->env)->GetArrayLength(j->env, a) : 0;
    uint64_t *p = (uint64_t *)jp_get(j, *n, 8);
    if (*n) (*j->env)->GetLongArrayRegion(j->env, a, 0, (jsize)*n, (jlong *)p);
    return p;
}
static jobject jp_at(Jp *j, jobjectArray a, int k) { return a && k < (*j->env)->GetArrayLength(j->env, a) ? (*j->env)->GetObjectArrayElement(j->env, a, k) : NULL; }
static void jp_let(Jp *j, jobject o) { if (o) (*j->env)->DeleteLocalRef(j->env, o); }    /* loops must not fill the table of references */
static uint32_t jp_count(Jp *j, jobjectArray a) { return a ? (uint32_t)(*j->env)->GetArrayLength(j->env, a) : 0; }
static const char **jp_texts(Jp *j, jobjectArray a, uint32_t *n) {
    *n = jp_count(j, a);
    const char **t = (const char **)jp_get(j, (uint64_t)*n + 1, sizeof *t);
    for (uint32_t k = 0; k < *n && OK; k++) { jobject o = jp_at(j, a, (int)k); t[k] = jp_must(j, (jbyteArray)o); jp_let(j, o); }
    return t;
}

/* ---- columns */

static uint8_t *jp_col_bytes(Jp *j, jobjectArray c, int k, uint64_t *n) { jobject o = jp_at(j, c, k); uint8_t *p = jp_in(j, (jbyteArray)o, n); jp_let(j, o); return p; }
static uint8_t *jp_values(Jp *j, jobjectArray c, int w, uint64_t *n) {      /* n: numbers */
    jarray a = (jarray)jp_at(j, c, JP_COL_VALUES);
    *n = 0;
    if (!a || (w != 1 && w != 2 && w != 4 && w != 8)) { jp_fail(j, VU_E_ARG, "a column has no values"); jp_let(j, a); return NULL; }
    jsize l = (*j->env)->GetArrayLength(j->env, a);
    uint8_t *p = (uint8_t *)jp_get(j, (uint64_t)l, (uint64_t)w);
    void *q = l ? (*j->env)->GetPrimitiveArrayCritical(j->env, a, NULL) : NULL;
    if (q) { memcpy(p, q, (size_t)l * (size_t)w); (*j->env)->ReleasePrimitiveArrayCritical(j->env, a, q, JNI_ABORT); }
    else if (l) jp_fail(j, VU_E_FULL, "out of memory");
    jp_let(j, a);
    *n = (uint64_t)l;
    return p;
}
static const uint8_t *jp_pieces(Jp *j, jobjectArray c, uint64_t **ends, uint64_t *n) {      /* data and n + 1 offsets -> n ends */
    uint64_t nd, no;
    const uint8_t *d = jp_col_bytes(j, c, JP_COL_DATA, &nd);
    jobject a = jp_at(j, c, JP_COL_OFFSETS);
    uint64_t *o = jp_longs(j, (jlongArray)a, &no);
    jp_let(j, a);
    *n = 0; *ends = NULL;
    if (!d || !no || o[0]) { jp_fail(j, VU_E_ARG, "a column has no data"); return NULL; }
    for (uint64_t r = 1; r < no; r++) if (o[r] < o[r - 1] || o[r] > nd) { jp_fail(j, VU_E_ARG, "the offsets of a column do not fit its data"); return NULL; }
    *ends = o + 1; *n = no - 1;
    return d;
}
static void jp_extra(Jp *j, jobjectArray c, double x[JP_X_SIZE]) {
    jdoubleArray a = (jdoubleArray)jp_at(j, c, JP_COL_EXTRA);
    for (int k = 0; k < JP_X_SIZE; k++) x[k] = NAN;
    if (a && (*j->env)->GetArrayLength(j->env, a) == JP_X_SIZE) (*j->env)->GetDoubleArrayRegion(j->env, a, 0, JP_X_SIZE, x);
    jp_let(j, a);
}
/* rows of arrays, back to back. Rows that are null take no room with a shape for each row, and one place with one shape for all (as they are read) */
static uint64_t jp_array(Jp *j, jobjectArray c, int code, const uint8_t *valid, uint64_t nvalid, W5Arr *a) {
    uint64_t nm, ns, count, rows, size = 1;
    jobject mo = jp_at(j, c, JP_COL_META), so = jp_at(j, c, JP_COL_SHAPES);
    const int32_t *m = (const int32_t *)jp_ints(j, (jintArray)mo, &nm);
    const uint32_t *s = jp_ints(j, (jintArray)so, &ns);
    jp_let(j, mo); jp_let(j, so);
    if (nm != JP_M_SIZE) { jp_fail(j, VU_E_ARG, "a bad column"); return 0; }
    uint32_t nd = (uint32_t)m[JP_M_DIMS]; int w = m[JP_M_WIDTH];
    uint8_t *d = jp_values(j, c, w, &count);
    if (!OK) return 0;
    if (!nd || nd > 8 || ns % nd || (m[JP_M_FIXED] && ns != nd)) { jp_fail(j, VU_E_ARG, "arrays need a shape of 1 to 8 numbers"); return 0; }
    a->code = code; a->ek = (char)(m[JP_M_ELEMENT] == 'b' ? 'u' : m[JP_M_ELEMENT]); a->ew = w; a->data = d; a->ndim = nd;
    double x[JP_X_SIZE];
    jp_extra(j, c, x);
    if (!isnan(x[JP_X_MAX_RMSE])) { a->lossy = 1; a->max_rmse = x[JP_X_MAX_RMSE]; }
    if (!isnan(x[JP_X_SIMILARITY])) { a->lossy = 1; a->has_similarity = 1; a->similarity = x[JP_X_SIMILARITY]; }
    if (!m[JP_M_FIXED]) {
        uint64_t all = 0;
        rows = ns / nd; a->shapes = s;
        for (uint64_t r = 0; r < rows; r++) {
            uint64_t x = 1;
            for (uint32_t q = 0; q < nd; q++) { uint32_t e = s[r * nd + q]; x = e && x > count / e ? count + 1 : x * e; }
            if (x > count - all) { jp_fail(j, VU_E_ARG, "the values of an array column do not fit its shapes"); return 0; }
            all += x;
        }
        if (all != count) jp_fail(j, VU_E_ARG, "the values of an array column do not fit its shapes");
        return rows;
    }
    a->shape = s;
    for (uint32_t q = 0; q < nd; q++) size = s[q] && size > count / s[q] ? count + 1 : size * s[q];
    if (size && !count) return 0;
    if (!size || count % size) { jp_fail(j, VU_E_ARG, "the values of an array column do not fit its shape"); return 0; }
    rows = count / size;
    if (valid && nvalid == rows && memchr(valid, 0, (size_t)rows)) {   /* the library takes one shape for all rows only without nulls */
        uint32_t *each = (uint32_t *)jp_get(j, rows * nd, 4);
        uint64_t to = 0, b = size * (uint64_t)w;
        for (uint64_t r = 0; r < rows; r++) if (valid[r]) { memcpy(each + r * nd, s, nd * 4); memmove(d + to, d + r * b, b); to += b; }
        a->shape = NULL; a->shapes = each;
    }
    return rows;
}
/* structs, enums, bytes, complex numbers, fractions: pieces, each value JSON (bytes: as they are), and a form. Complex numbers also as floats, re im re im ..; enums also as they are read */
static void jp_form_in(Jp *j, jobjectArray c, const int32_t *m, uint64_t nv, W5In *in) {
    static const char *const names[] = {"struct", "enum", "complex", "fraction", "bytes"};
    const int q = m[JP_M_KIND];
    const char *kind = names[q - JP_STRUCT], *form;
    uint64_t *ends = NULL, n = 0, l = 0;
    W5In t = *in;
    jobject v = jp_at(j, c, JP_COL_VALUES), f = jp_at(j, c, JP_COL_TYPES);
    const int flat = v && (q == JP_ENUM || q == JP_COMPLEX);
    form = jp_text(j, (jbyteArray)f);
    jp_let(j, v); jp_let(j, f);
    if (flat && (q == JP_ENUM ? m[JP_M_WIDTH] != 4 : m[JP_M_ELEMENT] != 'f' || m[JP_M_WIDTH] < 4)) { jp_fail(j, VU_E_ARG, "a bad column"); return; }
    const void *x = flat ? jp_values(j, c, m[JP_M_WIDTH], &n) : NULL;
    if (flat && q == JP_COMPLEX) { if (n % 2) jp_fail(j, VU_E_ARG, "complex numbers are re, im, re, im .."); n /= 2; }
    else t.bytes = jp_pieces(j, c, &ends, flat ? &l : &n);
    if (OK && in->valid && nv != n) jp_fail(j, VU_E_ARG, "column '%.60s' has %llu marks for nulls and %llu values", (const char *)in->name, (unsigned long long)nv, (unsigned long long)n);
    if (!OK) return;
    int bad = 0;
    t.kind = W5I_TEXT; t.rows = n; t.ends = ends;
    if (flat && q == JP_COMPLEX) w5_complex_in(&t, x, m[JP_M_WIDTH], in, &j->keep);
    else if (flat) { t.codes = (const uint32_t *)x; t.lbytes = t.bytes; t.lends = ends; t.nlevels = (uint32_t)l; t.bytes = NULL; t.ends = NULL; bad = w5_enum_in(&t, form, in, &j->keep, E); }
    else bad = w5_form_in(&t, q == JP_BYTES ? W5F_RAW : W5F_JSON, kind, form ? form : w5_form_type((uint32_t)m[JP_M_DTYPE]), in, &j->keep, E);
    if (bad) j->rc = VU_E_ARG;
}
static void jp_column_in(Jp *j, jobjectArray c, W5In *in) {
    static const int kinds[] = {[JP_NUMBER] = W5I_NUMBERS, [JP_DATETIME] = W5I_DATETIME, [JP_DECIMAL] = W5I_DECIMAL, [JP_CHAR] = W5I_CHAR, [JP_LABELS] = W5I_LABELS, [JP_TEXT] = W5I_TEXT,
        [JP_JSON] = W5I_DOCS, [JP_YAML] = W5I_DOCS, [JP_TABLE] = W5I_TABLE, [JP_FILE] = W5I_FILES, [JP_URL] = W5I_URL, [JP_EMAIL] = W5I_EMAIL, [JP_PHONE] = W5I_PHONE, [JP_ARRAY] = W5I_ARRAY, [JP_CLIPS] = W5I_CLIPS,
        [JP_STRUCT] = W5I_STRUCT, [JP_ENUM] = W5I_ENUM, [JP_COMPLEX] = W5I_COMPLEX, [JP_FRACTION] = W5I_FRACTION, [JP_BYTES] = W5I_BYTES};
    uint64_t nm, nn, nv, n = 0;
    jobject mo = jp_at(j, c, JP_COL_META);
    const int32_t *m = (const int32_t *)jp_ints(j, (jintArray)mo, &nm);
    jp_let(j, mo);
    in->name = jp_col_bytes(j, c, JP_COL_NAME, &nn); in->name_len = (uint32_t)nn;
    if (nm != JP_M_SIZE || !in->name || m[JP_M_KIND] < 0 || m[JP_M_KIND] > JP_BYTES) { jp_fail(j, VU_E_ARG, "a bad column"); return; }
    uint32_t dtype = (uint32_t)m[JP_M_DTYPE];
    in->kind = kinds[m[JP_M_KIND]];
    in->valid = jp_col_bytes(j, c, JP_COL_VALID, &nv);
    if (m[JP_M_KIND] >= JP_STRUCT) { jp_form_in(j, c, m, nv, in); return; }
    switch (in->kind) {
    case W5I_NUMBERS:
        in->nk = (char)m[JP_M_ELEMENT]; in->nw = m[JP_M_WIDTH]; in->values = jp_values(j, c, in->nw, &n);
        if (in->nk == 'f' && in->nw < 4) jp_fail(j, VU_E_ARG, "floats of 16 bits are for arrays only");
        break;
    case W5I_DATETIME: case W5I_DECIMAL: {
        int64_t *x = (int64_t *)(void *)jp_values(j, c, 8, &n);
        in->nk = 'i'; in->nw = 8; in->values = x; in->unit = m[JP_M_UNIT]; in->places = m[JP_M_PLACES];
        if (in->kind == W5I_DATETIME && x && in->valid && nv == n) {   /* a date that is not there is a value, not a mark beside it */
            for (uint64_t r = 0; r < n; r++) if (!in->valid[r]) x[r] = INT64_MIN;
            in->valid = NULL;
        }
        break;
    }
    case W5I_CHAR: case W5I_LABELS:
        in->codes = (const uint32_t *)(void *)jp_values(j, c, 4, &n);
        if (in->kind == W5I_LABELS && OK) {
            uint64_t nl, *ends;
            in->lbytes = jp_pieces(j, c, &ends, &nl); in->lends = ends; in->nlevels = (uint32_t)nl; in->ordered = m[JP_M_ORDERED];
            for (uint64_t r = 0; r < n && OK; r++) if (in->codes[r] >= nl && !(in->valid && r < nv && !in->valid[r])) jp_fail(j, VU_E_ARG, "a label has no name");
        }
        break;
    case W5I_ARRAY: n = jp_array(j, c, dtype >= 0xE1 && dtype <= 0xE6 ? (int)dtype : 0xE4, in->valid, nv, &in->arr); break;
    case W5I_CLIPS: {
        jobjectArray v = (jobjectArray)jp_at(j, c, JP_COL_VIDEO), a = (jobjectArray)jp_at(j, c, JP_COL_AUDIO);
        if (!v || !a) { jp_fail(j, VU_E_ARG, "clips need video and audio"); return; }
        n = jp_array(j, v, 0xE2, in->valid, nv, &in->arr);
        if (jp_array(j, a, 0xE3, in->valid, nv, &in->audio) != n) jp_fail(j, VU_E_ARG, "video and audio of clips must have the same rows");
        jp_let(j, v); jp_let(j, a);
        double x[JP_X_SIZE];
        jp_extra(j, c, x);
        if (!isnan(x[JP_X_FPS])) { in->has_fps = 1; in->fps = x[JP_X_FPS]; }
        if (!isnan(x[JP_X_RATE])) { in->has_rate = 1; in->sample_rate = x[JP_X_RATE]; }
        break;
    }
    default: {
        uint64_t *ends, nk;
        in->bytes = jp_pieces(j, c, &ends, &n); in->ends = ends;
        in->types = jp_col_bytes(j, c, JP_COL_TYPES, &in->types_len);
        if (in->kind == W5I_FILES) in->arr.code = (dtype >= 0xE1 && dtype <= 0xE3) || dtype == W5T_VCOL ? (int)dtype : 0xE1;
        if (in->kind == W5I_DOCS) { in->yaml = m[JP_M_KIND] == JP_YAML; in->mode = m[JP_M_MODE]; in->lossless_yaml = m[JP_M_LOSSLESS]; in->key = jp_col_bytes(j, c, JP_COL_KEY, &nk); in->key_len = (uint32_t)nk; }
    }
    }
    in->rows = n;
    if (in->valid && nv != n) jp_fail(j, VU_E_ARG, "column '%.60s' has %llu marks for nulls and %llu values", (const char *)in->name, (unsigned long long)nv, (unsigned long long)n);
}
static W5In *jp_columns_in(Jp *j, jobjectArray a, uint32_t *n) {     /* NULL for null */
    *n = jp_count(j, a);
    if (!a) return NULL;
    W5In *in = (W5In *)jp_get(j, (uint64_t)*n + 1, sizeof *in);
    for (uint32_t k = 0; k < *n && OK; k++) {
        jobject c = jp_at(j, a, (int)k);
        if (!c) jp_fail(j, VU_E_ARG, "a column is null"); else jp_column_in(j, (jobjectArray)c, &in[k]);
        jp_let(j, c);
        if (OK && in[k].rows != in[0].rows) jp_fail(j, VU_E_ARG, "columns of one batch must have the same number of rows");
    }
    return in;
}

static jarray jp_values_out(Jp *j, char k, int w, const void *p, uint64_t n) {
    JNIEnv *env = j->env;
    if (n > INT32_MAX - 8) { jp_fail(j, VU_E_LIMIT, "too much for one array of Java: read fewer rows at once"); return NULL; }
    jsize l = (jsize)n;
    jarray a = NULL;
    if (w == 1) { if ((a = (*env)->NewByteArray(env, l)) && l) (*env)->SetByteArrayRegion(env, (jbyteArray)a, 0, l, (const jbyte *)p); }
    else if (w == 2) { if ((a = (*env)->NewShortArray(env, l)) && l) (*env)->SetShortArrayRegion(env, (jshortArray)a, 0, l, (const jshort *)p); }
    else if (w == 4 && k == 'f') { if ((a = (*env)->NewFloatArray(env, l)) && l) (*env)->SetFloatArrayRegion(env, (jfloatArray)a, 0, l, (const jfloat *)p); }
    else if (w == 4) { if ((a = (*env)->NewIntArray(env, l)) && l) (*env)->SetIntArrayRegion(env, (jintArray)a, 0, l, (const jint *)p); }
    else if (w == 8 && k == 'f') { if ((a = (*env)->NewDoubleArray(env, l)) && l) (*env)->SetDoubleArrayRegion(env, (jdoubleArray)a, 0, l, (const jdouble *)p); }
    else if (w == 8) { if ((a = (*env)->NewLongArray(env, l)) && l) (*env)->SetLongArrayRegion(env, (jlongArray)a, 0, l, (const jlong *)p); }
    else jp_fail(j, VU_E_UNSUPPORTED, "a type of numbers that this package does not know");
    jp_thrown(j);
    return a;
}
static jlongArray jp_offsets(Jp *j, const uint64_t *ends, uint64_t n) {      /* one 0 in front */
    static const jlong zero = 0;
    jlongArray a = (jlongArray)(n < INT32_MAX - 8 ? (*j->env)->NewLongArray(j->env, (jsize)n + 1) : NULL);
    if (!a) { jp_fail(j, VU_E_LIMIT, "too much for one array of Java: read fewer rows at once"); return NULL; }
    (*j->env)->SetLongArrayRegion(j->env, a, 0, 1, &zero);
    if (n) (*j->env)->SetLongArrayRegion(j->env, a, 1, (jsize)n, (const jlong *)ends);
    return a;
}
static void jp_put(Jp *j, jobjectArray a, int k, jobject o) { if (!jp_thrown(j) && a && o) (*j->env)->SetObjectArrayElement(j->env, a, k, o); jp_let(j, o); }
static jobjectArray jp_column_out(Jp *j, const uint8_t *name, uint64_t nl, const char *form, const W5Val *v) {      /* form: or NULL */
    JNIEnv *env = j->env;
    jint m[JP_M_SIZE] = {0};
    uint64_t n = v->rows, count = n;
    if (n > INT32_MAX - 8) { jp_fail(j, VU_E_LIMIT, "too many rows for one array of Java: read fewer at once"); return NULL; }
    jobjectArray c = (*env)->NewObjectArray(env, JP_COL_SIZE, jp_object, NULL);
    if (!c) { jp_thrown(j); return NULL; }
    m[JP_M_DTYPE] = (jint)v->dtype; m[JP_M_ROWS] = (jint)n; m[JP_M_UNIT] = v->unit; m[JP_M_PLACES] = v->places;
    jp_put(j, c, JP_COL_NAME, jp_give(env, name, nl));
    if (OK && v->valid) jp_put(j, c, JP_COL_VALID, jp_give(env, v->valid, n));
    if (OK && form) jp_put(j, c, JP_COL_TYPES, jp_give(env, form, strlen(form)));
    char k = 'u'; int w = 4;
    switch (v->kind) {
    case W5V_NUMBERS: m[JP_M_KIND] = JP_NUMBER; k = v->dtype == 0x30 ? 'b' : v->k; w = v->w; break;      /* 0x30: bool */
    case W5V_DATETIME: m[JP_M_KIND] = JP_DATETIME; k = 'i'; w = 8; break;
    case W5V_DECIMAL: m[JP_M_KIND] = JP_DECIMAL; k = 'i'; w = 8; break;
    case W5V_CHAR: m[JP_M_KIND] = JP_CHAR; break;
    case W5V_LABELS: m[JP_M_KIND] = v->dtype == W5T_ENUM ? JP_ENUM : JP_LABELS; break;
    case W5V_CLIPS:
        m[JP_M_KIND] = JP_CLIPS; w = 0;
        if (OK) jp_put(j, c, JP_COL_VIDEO, jp_column_out(j, (const uint8_t *)"video", 5, NULL, v->video));
        if (OK) jp_put(j, c, JP_COL_AUDIO, jp_column_out(j, (const uint8_t *)"audio", 5, NULL, v->audio));
        break;
    case W5V_ARRAY:
        m[JP_M_KIND] = JP_ARRAY; k = v->k; w = v->w; m[JP_M_DIMS] = (jint)v->ndim; m[JP_M_FIXED] = v->fixed;
        if (v->fixed) for (uint32_t d = 0; d < v->ndim; d++) count *= v->shape[d];
        else {
            count = 0;
            for (uint64_t r = 0; r < n; r++) { uint64_t x = !v->valid || v->valid[r]; for (uint32_t d = 0; d < v->ndim; d++) x *= v->shapes[r * v->ndim + d]; count += x; }
        }
        if (OK) jp_put(j, c, JP_COL_SHAPES, jp_values_out(j, 'i', 4, v->fixed ? v->shape : v->shapes, v->fixed ? v->ndim : n * v->ndim));
        break;
    default:
        m[JP_M_KIND] = v->dtype == W5T_STRUCT ? JP_STRUCT : W5T_IS_COMPLEX(v->dtype) ? JP_COMPLEX : W5T_IS_FRACTION(v->dtype) ? JP_FRACTION : v->dtype == W5T_BYTE || v->dtype == W5T_BYTES ? JP_BYTES : v->dtype == W5T_TABLE ? JP_TABLE : v->json ? JP_JSON : v->formats ? JP_FILE : JP_TEXT; w = 0;
        if (OK) jp_put(j, c, JP_COL_DATA, jp_give(env, v->bytes, n ? v->ends[n - 1] : 0));
        if (OK) jp_put(j, c, JP_COL_OFFSETS, jp_offsets(j, v->ends, n));
        if (OK && v->formats) jp_put(j, c, JP_COL_FORMATS, jp_give(env, v->formats, n));
    }
    if (w) {
        m[JP_M_ELEMENT] = k; m[JP_M_WIDTH] = w;
        if (OK) jp_put(j, c, JP_COL_VALUES, jp_values_out(j, k, w, v->data, count));
    }
    if (v->kind == W5V_LABELS && OK) {
        jp_put(j, c, JP_COL_DATA, jp_give(env, v->lbytes, v->nlevels ? v->lends[v->nlevels - 1] : 0));
        if (OK) jp_put(j, c, JP_COL_OFFSETS, jp_offsets(j, v->lends, v->nlevels));
    }
    jintArray mo = OK ? (*env)->NewIntArray(env, JP_M_SIZE) : NULL;
    if (mo) (*env)->SetIntArrayRegion(env, mo, 0, JP_M_SIZE, m);
    jp_put(j, c, JP_COL_META, mo);
    return c;
}
/* the columns cols of a table; v is freed */
static jobjectArray jp_columns_out(Jp *j, W5Many *s, const uint32_t *cols, uint32_t n, W5Val *v) {
    jobjectArray a = OK ? (*j->env)->NewObjectArray(j->env, (jsize)n, jp_object, NULL) : NULL;
    if (OK) jp_thrown(j);
    for (uint32_t k = 0; k < n; k++) {
        if (OK) { uint32_t nl = 0; const uint8_t *name = w5set_col_name(s, cols[k], &nl); char *form = w5_form_kind(v[k].dtype) ? w5set_form(s, cols[k]) : NULL; jp_put(j, a, (int)k, jp_column_out(j, name, nl, form, &v[k])); free(form); }
        w5v_free(&v[k]);
    }
    return a;
}
static jlongArray jp_ids(Jp *j, uint64_t *x, uint64_t n) {           /* row numbers; x is freed */
    jlongArray a = OK ? (jlongArray)jp_values_out(j, 'i', 8, x, n) : NULL;
    free(x);
    return a;
}
static jbyteArray jp_json(Jp *j, WJBuf *b) { jbyteArray a = OK && b->p ? jp_give(j->env, b->p, b->n) : NULL; free(b->p); return a; }
static jbyteArray jp_out(Jp *j, VgoOut *o) { jbyteArray a = OK && o->p ? jp_give(j->env, o->p, o->n) : NULL; vgo_free(o->p); o->p = NULL; return a; }
static jbyteArray jp_str(Jp *j, const char *s) { return OK && s ? jp_give(j->env, s, strlen(s)) : NULL; }

static W5Pred *jp_preds(Jp *j, jobjectArray a, uint32_t *n) {        /* each Object[]{int[]{column, op}, byte[] value, byte[] value2} */
    *n = jp_count(j, a);
    W5Pred *p = (W5Pred *)jp_get(j, (uint64_t)*n + 1, sizeof *p);
    for (uint32_t k = 0; k < *n && OK; k++) {
        jobjectArray t = (jobjectArray)jp_at(j, a, (int)k); jobject h = jp_at(j, t, 0); uint64_t l;
        const uint32_t *x = jp_ints(j, (jintArray)h, &l);
        if (l != 2 || x[1] > W5_OP_PREFIX) { jp_fail(j, VU_E_ARG, "a bad test"); return p; }
        p[k].col = x[0]; p[k].op = (uint8_t)x[1];
        p[k].val = jp_col_bytes(j, t, 1, &p[k].val_len); p[k].val2 = jp_col_bytes(j, t, 2, &p[k].val2_len);
        if ((!p[k].val && x[1] != W5_OP_IS_NULL && x[1] != W5_OP_IS_NOT_NULL) || (!p[k].val2 && x[1] == W5_OP_BETWEEN)) jp_fail(j, VU_E_ARG, "a test has no value");
        jp_let(j, h); jp_let(j, t);
    }
    return p;
}
static W5Write *jp_options(Jp *j, jobjectArray o, uint64_t *made) {
    W5Write *w = (W5Write *)jp_get(j, 1, sizeof *w);
    uint64_t n;
    w5_write_defaults(w);
    w->version_made = made;
    if (!o) return w;
    jobject h = jp_at(j, o, 0); const int64_t *x = (const int64_t *)jp_longs(j, (jlongArray)h, &n);
    jp_let(j, h);
    if (n != JP_W_SIZE) { jp_fail(j, VU_E_ARG, "bad options"); return w; }
#define JP_W(field, k, type) if (x[k] != INT64_MIN) w->field = (type)x[k]
    JP_W(level, JP_W_LEVEL, int); JP_W(optimize, JP_W_OPTIMIZE, int); JP_W(read_speed, JP_W_READ_SPEED, double); JP_W(chunk_bytes, JP_W_CHUNK_BYTES, uint64_t);
    JP_W(partition_rows, JP_W_PARTITION_ROWS, uint64_t); JP_W(threads, JP_W_THREADS, int); JP_W(vocabulary, JP_W_VOCABULARY, int); JP_W(filters, JP_W_FILTERS, int);
    JP_W(max_changes, JP_W_MAX_CHANGES, uint32_t); JP_W(safe, JP_W_SAFE, int); JP_W(hashes, JP_W_HASHES, int); JP_W(versioned, JP_W_VERSIONED, int);
    JP_W(forget_order, JP_W_FORGET_ORDER, int); JP_W(qat, JP_W_QAT, int); JP_W(keep_days, JP_W_KEEP_DAYS, uint32_t); JP_W(lepton, JP_W_LEPTON, int);
#undef JP_W
    if (x[JP_W_BUDGET_MS] != INT64_MIN) w->budget = (double)x[JP_W_BUDGET_MS] / 1000;
    if (x[JP_W_FEC] != INT64_MIN) { if (x[JP_W_FEC] < 0 || x[JP_W_FEC] > 50) jp_fail(j, VU_E_ARG, "fecPercent is 0 to 50"); w->fec_pct = (uint8_t)x[JP_W_FEC]; }
    if (x[JP_W_PURGE_LATER] != INT64_MIN) w->purge = x[JP_W_PURGE_LATER] == 1 ? W5_PURGE_LATER : W5_PURGE_NOW;
    w->cluster_by = jp_col_bytes(j, o, 1, &n); w->cluster_len = (uint32_t)n;
    h = jp_at(j, o, 2); w->scope_name = jp_text(j, (jbyteArray)h); jp_let(j, h);
    h = jp_at(j, o, 3); w->version_label = jp_text(j, (jbyteArray)h); jp_let(j, h);
    h = jp_at(j, o, 5);
    { const char *perms = jp_text(j, (jbyteArray)h); if (OK) { const int rc = w5_change_more(w, x[JP_W_NEW_NAMES] == 1, perms, x[JP_W_VERSIONS_INSIDE] == 0, E); if (rc) j->rc = rc; } }
    jp_let(j, h);
    h = jp_at(j, o, 4); if (h) w->hash_dir = jp_texts(j, (jobjectArray)h, &w->nhash_dir); jp_let(j, h);
    return w;
}

/* ---------------------------------------------------------------- tables */

#define FN(type) static type JNICALL
#define ARGS JNIEnv *env, jclass cls
#define P(type, h) ((type *)(intptr_t)(h))
#define H(p) ((jlong)(intptr_t)(p))

FN(jlong) jn_open(ARGS, jbyteArray path, jlong version) {
    JP; const char *p = jp_must(j, path); W5Many *s = NULL;
    if (OK && !(s = w5set_open_at(p, 2, (uint64_t)version, E))) jp_w5(j, 1);
    jp_end(j);
    return H(s);
}
/* found[0]: the fingerprint of the key that signed, found[1]: the signed lines "name=value", found[2]: who has sealed it. flags: 1 parts, 2 no NaN, 4 a seal is needed, 8 who sealed it is trusted */
FN(jlong) jn_open_safe(ARGS, jbyteArray path, jobjectArray keys, jbyteArray file, jlong least, jbyteArray secret, jint flags, jobjectArray skeys, jbyteArray spass, jbyteArray sset, jlong sleast, jobjectArray found) {
    JP; W5SafeOpt o; char fp[65] = "", by[65] = ""; W5Many *s = NULL;
    memset(&o, 0, sizeof o);
    const char *p = jp_must(j, path);
    o.keys = jp_texts(j, keys, &o.nkeys); o.file = jp_text(j, file); o.min_version = (uint64_t)least; o.secret = secret ? jp_secret(j, secret) : NULL;
    o.seal_keys = jp_texts(j, skeys, &o.nseal_keys); o.seal_password = jp_text(j, spass); o.seal_set = jp_text(j, sset); o.min_seal = (uint64_t)sleast; o.sealed_by = by;
    o.need_seal = (flags & 4) != 0; o.trust_sealed = (flags & 8) != 0;
    o.parts = (flags & 1) != 0; o.no_nan = (flags & 2) != 0; o.attributes = (char *)jp_get(j, 4097, 1);
    if (OK && !(s = w5set_open_safe(p, &o, fp, E))) jp_w5(j, 1);
    if (OK) { jp_put(j, found, 0, jp_str(j, fp)); jp_put(j, found, 1, jp_str(j, o.attributes)); jp_put(j, found, 2, jp_str(j, by)); }
    if (!OK && s) { w5set_close(s); s = NULL; }
    jp_end(j);
    return H(s);
}
FN(void) jn_box_program(ARGS, jbyteArray path) { JP; const char *p = jp_text(j, path); if (OK) vcol_box_program(p); jp_end(j); }
FN(jlong) jn_open_sealed(ARGS, jbyteArray path, jbyteArray secret) {
    JP; const char *p = jp_must(j, path); const uint8_t *k = jp_secret(j, secret); W5Many *s = NULL;
    if (OK && !(s = w5set_open_sealed(p, k, 2, E))) jp_w5(j, 1);
    jp_end(j);
    return H(s);
}
FN(void) jn_table_close(ARGS, jlong t) { (void)env; (void)cls; w5set_close(P(W5Many, t)); }
/* {long[]{rows, version}, then for every column: byte[] name, byte[] type, long[]{dtype, group, segments, width, nulls, hash directory, time tree}} */
FN(jobjectArray) jn_table_info(ARGS, jlong t) {
    JP; W5Many *s = P(W5Many, t); uint32_t nc = w5set_ncols(s);
    uint64_t head[2] = {w5set_rows(s), w5set_version(s)};
    jobjectArray a = nc < INT32_MAX / 3 - 1 ? (*env)->NewObjectArray(env, (jsize)(1 + 3 * nc), jp_object, NULL) : NULL;
    if (!a) jp_fail(j, VU_E_LIMIT, "too many columns");
    if (OK) jp_put(j, a, 0, jp_values_out(j, 'i', 8, head, 2));
    for (uint32_t c = 0; c < nc && OK; c++) {
        uint32_t n = 0; const uint8_t *name = w5set_col_name(s, c, &n); W5ColInfo i;
        memset(&i, 0, sizeof i);
        (void)w5set_col_info(s, c, &i);
        uint64_t x[7] = {w5set_col_dtype(s, c), i.group_id, i.nsegments, i.width, i.nulls, i.has_hashdir != 0, i.has_timetree != 0};
        jp_put(j, a, (int)(1 + 3 * c), jp_give(env, name, n));
        if (OK) jp_put(j, a, (int)(2 + 3 * c), jp_str(j, w5r_type_name(w5set_col_dtype(s, c))));
        if (OK) jp_put(j, a, (int)(3 + 3 * c), jp_values_out(j, 'i', 8, x, 7));
    }
    jp_end(j);
    return a;
}
FN(jint) jn_table_column(ARGS, jlong t, jbyteArray name) {            /* also a part: place.x */
    JP; uint64_t n; const uint8_t *s = jp_in(j, name, &n); int64_t c = -1;
    if (!s || n > UINT32_MAX || (c = w5set_find_col(P(W5Many, t), s, (uint32_t)n)) < 0) jp_fail(j, VU_E_NOTFOUND, "no column '%.200s'", s ? (const char *)s : "");
    jp_end(j);
    return (jint)c;
}
FN(jbyteArray) jn_table_form(ARGS, jlong t, jint col) {
    JP; char *f = w5set_form(P(W5Many, t), (uint32_t)col); jbyteArray a = jp_str(j, f);
    free(f);
    jp_end(j);
    return a;
}
FN(jlongArray) jn_table_stats(ARGS, jlong t) {                       /* file bytes, logical bytes, rows, FEC bytes, columns, segments, groups, container, FEC */
    JP; W5FileStats s; jlongArray a = NULL;
    memset(&s, 0, sizeof s);
    jp_w5(j, w5set_stats(P(W5Many, t), &s, E));
    uint64_t x[9] = {s.file_bytes, s.logical_bytes, s.rows, s.fec_bytes, s.ncols, s.nsegments, s.ngroups, s.is_container != 0, s.has_fec != 0};
    if (OK) a = (jlongArray)jp_values_out(j, 'i', 8, x, 9);
    jp_end(j);
    return a;
}
FN(void) jn_table_verify(ARGS, jlong t) { JP; jp_w5(j, w5set_verify(P(W5Many, t), E)); jp_end(j); }

static uint32_t *jp_cols(Jp *j, W5Many *s, jintArray cols, uint32_t *n) {
    uint64_t l; uint32_t *c = jp_ints(j, cols, &l);
    for (uint64_t k = 0; k < l; k++) if (!w5set_dtype(s, c[k])) jp_fail(j, VU_E_ARG, "no column %u", c[k]);
    if (!l) jp_fail(j, VU_E_ARG, "no columns");
    *n = (uint32_t)l;
    return c;
}
static void jp_range(Jp *j, W5Many *s, uint64_t start, uint64_t count) {
    uint64_t n = w5set_rows(s);
    if (start > n || count > n - start) jp_fail(j, VU_E_ARG, "rows out of range: the table has %llu", (unsigned long long)n);
}
/* ranges: start, count, start, count ..: the rows of all of them one after another */
FN(jobjectArray) jn_table_read(ARGS, jlong t, jintArray cols, jlongArray ranges, jint threads) {
    JP; W5Many *s = P(W5Many, t); uint32_t nc; uint64_t n; jobjectArray a = NULL;
    uint32_t *c = jp_cols(j, s, cols, &nc); uint64_t *g = jp_longs(j, ranges, &n);
    for (uint64_t k = 0; k + 1 < n; k += 2) jp_range(j, s, g[k], g[k + 1]);
    W5Range *r = (W5Range *)jp_get(j, n / 2 + 1, sizeof *r); W5Val *v = (W5Val *)jp_get(j, (uint64_t)nc + 1, sizeof *v);
    for (uint64_t k = 0; k < n / 2; k++) { r[k].start = g[2 * k]; r[k].count = g[2 * k + 1]; }
    if (OK) { jp_w5(j, w5set_read_ranges(s, c, nc, r, n / 2, threads, v, E)); a = jp_columns_out(j, s, c, nc, v); }
    jp_end(j);
    return a;
}
FN(jobjectArray) jn_table_take(ARGS, jlong t, jintArray cols, jlongArray rows) {
    JP; W5Many *s = P(W5Many, t); uint32_t nc; uint64_t n; jobjectArray a = NULL;
    uint32_t *c = jp_cols(j, s, cols, &nc); uint64_t *r = jp_longs(j, rows, &n); W5Val *v = (W5Val *)jp_get(j, (uint64_t)nc + 1, sizeof *v);
    for (uint64_t k = 0; k < n; k++) jp_range(j, s, r[k], 1);
    if (OK) { jp_w5(j, w5set_take(s, c, nc, r, n, v, E)); a = jp_columns_out(j, s, c, nc, v); }
    jp_end(j);
    return a;
}
/* path NULL: the column itself, else a path in its documents */
FN(jlongArray) jn_table_find(ARGS, jlong t, jint col, jbyteArray path, jbyteArray low, jbyteArray high) {
    JP; uint64_t nl, nh, n = 0, *rows = NULL;
    const char *p = jp_text(j, path); const uint8_t *l = jp_in(j, low, &nl), *h = jp_in(j, high, &nh);
    if (!l || !h) jp_fail(j, VU_E_ARG, "find needs a lowest and a highest value; for one of them there is filter");
    if (OK) jp_w5(j, p ? w5set_doc_find(P(W5Many, t), (uint32_t)col, p, l, nl, h, nh, &rows, &n, E) : w5set_find(P(W5Many, t), (uint32_t)col, l, nl, h, nh, &rows, &n, E));
    jlongArray a = jp_ids(j, rows, n);
    jp_end(j);
    return a;
}
FN(jobjectArray) jn_table_find_many(ARGS, jlong t, jint col, jobjectArray keys) {      /* -> {long[] rows, long[] offsets} */
    JP; W5In *in = (W5In *)jp_get(j, 1, sizeof *in); uint64_t *rows = NULL; jobjectArray a = NULL;
    jp_column_in(j, keys, in);
    uint64_t *ends = (uint64_t *)jp_get(j, in->rows, 8);
    if (OK) jp_w5(j, w5set_find_many(P(W5Many, t), (uint32_t)col, in, &rows, ends, E));
    if (OK && !(a = (*env)->NewObjectArray(env, 2, jp_object, NULL))) jp_thrown(j);
    jlongArray r = jp_ids(j, rows, in->rows ? ends[in->rows - 1] : 0);
    if (OK) { jp_put(j, a, 0, r); jp_put(j, a, 1, jp_offsets(j, ends, in->rows)); }
    jp_end(j);
    return a;
}
FN(jlongArray) jn_table_filter(ARGS, jlong t, jobjectArray tests, jboolean any) {
    JP; uint32_t np; uint64_t *rows = NULL, n = 0; W5Pred *p = jp_preds(j, tests, &np);
    if (OK) jp_w5(j, w5set_filter(P(W5Many, t), p, np, !any, &rows, &n, E));
    jlongArray a = jp_ids(j, rows, n);
    jp_end(j);
    return a;
}
FN(jlongArray) jn_table_row_ids(ARGS, jlong t, jlong start, jlong count) {
    JP; uint64_t *x = NULL;
    jp_range(j, P(W5Many, t), (uint64_t)start, (uint64_t)count);
    if (OK && !(x = (uint64_t *)malloc((size_t)count * 8 + 8))) jp_fail(j, VU_E_FULL, "out of memory");
    if (OK && count) jp_w5(j, w5set_row_ids(P(W5Many, t), (uint64_t)start, (uint64_t)count, x, E));
    jlongArray a = jp_ids(j, x, (uint64_t)count);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_table_field(ARGS, jlong t, jint col, jlong row, jbyteArray path) {      /* NULL: not there */
    JP; WJBuf b = {0}; const char *p = jp_must(j, path); int rc = 0;
    if (OK) { rc = w5set_field(P(W5Many, t), (uint32_t)col, (uint64_t)row, (const uint8_t *)p, strlen(p), &b, E); if (rc < 0) jp_w5(j, 1); }
    if (rc == 1) { free(b.p); memset(&b, 0, sizeof b); }
    jbyteArray a = jp_json(j, &b);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_table_fields(ARGS, jlong t, jint col) { JP; WJBuf b = {0}; jp_w5(j, w5set_fields(P(W5Many, t), (uint32_t)col, &b, E)); jbyteArray a = jp_json(j, &b); jp_end(j); return a; }
/* flags: 1 JSON lines, 2 row numbers, 4 escape */
FN(void) jn_table_dump(ARGS, jlong t, jbyteArray path, jobjectArray columns, jlongArray rows, jlong limit, jint flags) {
    JP; uint32_t nc; uint64_t n; const char *p = jp_must(j, path), **c = jp_texts(j, columns, &nc); uint64_t *r = rows ? jp_longs(j, rows, &n) : NULL;
    if (!r) n = 0;
    if (OK) { char no[600]; const int r = vcol_name_free(p, no, sizeof no); if (r) jp_fail(j, r, "%s", no); }
    FILE *f = OK ? fopen(p, "wb") : NULL;
    if (OK && !f) { int e = errno; jp_fail(j, vu_classify(e, NULL), "%.300s: %s", p, strerror(e)); }
    if (f) {
        jp_w5(j, w5_dump(P(W5Many, t), nc ? c : NULL, nc, r, n, limit, (flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0, f, E));
        int bad = ferror(f);
        if (fclose(f) || bad) jp_fail(j, VU_E_IO, "%.300s: it could not be written", p);
    }
    jp_end(j);
}

/* ---- a scan. sizes: start, count, batch rows, batch bytes, threads. The table must stay open longer */
FN(jlong) jn_scan_open(ARGS, jlong t, jintArray cols, jlongArray sizes, jobjectArray tests, jboolean any) {
    JP; W5Many *s = P(W5Many, t); W5ScanOpt o; uint64_t n; uint32_t nc; W5Scan *sc = NULL;
    memset(&o, 0, sizeof o);
    o.cols = jp_cols(j, s, cols, &nc); o.nc = nc;
    const uint64_t *x = jp_longs(j, sizes, &n);
    if (n != 5) jp_fail(j, VU_E_ARG, "bad options");
    if (OK) { o.start = x[0]; o.count = x[1]; o.batch_rows = x[2]; o.batch_bytes = x[3]; o.threads = (int)x[4]; o.match_any = any; o.preds = jp_preds(j, tests, &o.npreds); }
    if (OK && !(sc = w5scan_open_opt(s, &o, E))) jp_w5(j, 1);
    jp_end(j);
    return H(sc);
}
FN(jobjectArray) jn_scan_next(ARGS, jlong scan, jlong t, jintArray cols) {      /* cols as for jn_scan_open. {long[] rows, columns ..}; NULL at the end */
    JP; W5Many *s = P(W5Many, t); uint32_t nc; uint32_t *c = jp_cols(j, s, cols, &nc); W5Val *v = (W5Val *)jp_get(j, (uint64_t)nc + 1, sizeof *v); uint64_t got = 0; jobjectArray a = NULL;
    int rc = OK ? w5scan_next(P(W5Scan, scan), v, &got, E) : 0;
    if (rc < 0) jp_w5(j, 1);
    if (rc > 0) {
        uint64_t *r = (uint64_t *)jp_get(j, got, 8);
        w5scan_rows(P(W5Scan, scan), r);
        if (!(a = (*env)->NewObjectArray(env, 2, jp_object, NULL))) jp_thrown(j);
        if (OK) jp_put(j, a, 0, jp_values_out(j, 'i', 8, r, got));
        jobjectArray l = jp_columns_out(j, s, c, nc, v);              /* frees v also after an error */
        jp_put(j, a, 1, l);
    }
    jp_end(j);
    return a;
}
FN(void) jn_scan_seek(ARGS, jlong scan, jlong row) { (void)env; (void)cls; w5scan_seek(P(W5Scan, scan), (uint64_t)row); }
FN(void) jn_scan_close(ARGS, jlong scan) { (void)env; (void)cls; w5scan_close(P(W5Scan, scan)); }

/* ---- one value in pieces. size[0]: its size. 0: the value is null */
FN(jlong) jn_value_open(ARGS, jlong t, jint col, jlong row, jlongArray size) {
    JP; W5Blob *b = NULL; uint64_t n = 0;
    if (w5blob_open(P(W5Many, t), (uint32_t)col, (uint64_t)row, &b, &n, E) < 0) jp_w5(j, 1);
    if (b) { jlong x = (jlong)n; (*env)->SetLongArrayRegion(env, size, 0, 1, &x); }
    jp_end(j);
    return H(b);
}
FN(jint) jn_value_read(ARGS, jlong v, jbyteArray to, jint off, jint n) {
    JP; int64_t got = 0;
    if (n > 1 << 24) n = 1 << 24;                                      /* a stream may give less than asked */
    uint8_t *p = (uint8_t *)jp_get(j, (uint64_t)n, 1);
    if ((got = w5blob_read(P(W5Blob, v), p, (uint64_t)n, E)) < 0) jp_w5(j, 1); else if (got) (*env)->SetByteArrayRegion(env, to, off, (jsize)got, (const jbyte *)p);
    jp_end(j);
    return (jint)got;
}
FN(void) jn_value_seek(ARGS, jlong v, jlong at) { (void)env; (void)cls; w5blob_seek(P(W5Blob, v), (uint64_t)at); }
FN(void) jn_value_close(ARGS, jlong v) { (void)env; (void)cls; w5blob_close(P(W5Blob, v)); }

/* ---------------------------------------------------------------- writers. The options and what they point to live as long as the writer */

typedef struct { W5StreamWriter *w; JpBlock *keep; uint64_t made; } JpWriter;
static void jp_writer_free(JpWriter *w) { for (JpBlock *b = w->keep, *n; b; b = n) { n = b->next; free(b); } free(w); }

FN(jlong) jn_writer_open(ARGS, jbyteArray path, jint mode, jbyteArray key, jlong rows, jlong bytes, jobjectArray options) {
    JP; W5StreamOpt o; JpWriter *w = (JpWriter *)calloc(1, sizeof *w);
    if (!w) { (*env)->FatalError(env, "vcol: out of memory"); return 0; }
    memset(&o, 0, sizeof o);
    const char *p = jp_must(j, path); W5Write *opt = jp_options(j, options, &w->made);
    o.mode = mode; o.key = jp_text(j, key); o.batch_rows = (uint64_t)rows; o.batch_bytes = (uint64_t)bytes;
    if (OK && !(w->w = w5sw_open_opt(p, opt, &o, E))) jp_w5(j, 1);
    if (OK) { w->keep = j->b; j->b = NULL; } else { free(w); w = NULL; }
    jp_end(j);
    return H(w);
}
/* rows: NULL, or the numbers for update and delete. begin: one row whose values come in pieces */
FN(void) jn_writer_push(ARGS, jlong h, jlongArray rows, jobjectArray columns, jboolean begin) {
    JP; JpWriter *w = P(JpWriter, h); uint32_t nc; uint64_t n = 0; W5In *in = jp_columns_in(j, columns, &nc); uint64_t *r = rows ? jp_longs(j, rows, &n) : NULL;
    if (begin && (!nc || (r && n != 1))) jp_fail(j, VU_E_ARG, "one row at a time");
    if (OK) jp_w5(j, begin ? w5sw_begin(w->w, r, in, nc, E) : w5sw_push_rows(w->w, r, n, nc ? in : NULL, nc, E));
    jp_end(j);
}
FN(void) jn_writer_more(ARGS, jlong h, jint col, jbyteArray data, jint n) {
    JP; uint8_t *p = (uint8_t *)jp_get(j, (uint64_t)n, 1);
    if (n) (*env)->GetByteArrayRegion(env, data, 0, n, (jbyte *)p);
    if (!jp_thrown(j)) jp_w5(j, w5sw_more(P(JpWriter, h)->w, (uint32_t)col, p, (uint64_t)n, E));
    jp_end(j);
}
FN(void) jn_writer_end(ARGS, jlong h) { JP; jp_w5(j, w5sw_end(P(JpWriter, h)->w, E)); jp_end(j); }
FN(void) jn_writer_scan(ARGS, jlong h, jlong scan) { JP; jp_w5(j, w5sw_push_scan(P(JpWriter, h)->w, P(W5Scan, scan), E)); jp_end(j); }
FN(void) jn_writer_flush(ARGS, jlong h) { JP; jp_w5(j, w5sw_flush(P(JpWriter, h)->w, E)); jp_end(j); }
FN(jlongArray) jn_writer_finish(ARGS, jlong h) {                     /* rows, version. The writer is gone also after an error */
    JP; JpWriter *w = P(JpWriter, h); uint64_t x[2] = {0, 0};
    jp_w5(j, w5sw_finish(w->w, &x[0], E)); x[1] = w->made;
    jp_writer_free(w);
    jlongArray a = OK ? (jlongArray)jp_values_out(j, 'i', 8, x, 2) : NULL;
    jp_end(j);
    return a;
}
FN(void) jn_writer_abort(ARGS, jlong h) { (void)env; (void)cls; JpWriter *w = P(JpWriter, h); w5sw_abort(w->w); jp_writer_free(w); }

/* ---------------------------------------------------------------- changes of whole files. They give the version made, 0: none */

FN(jlong) jn_write(ARGS, jint how, jbyteArray path, jobjectArray columns, jobjectArray options) {      /* how: 0 write, 1 append, 2 append columns */
    JP; uint64_t made = 0, gen = 0; uint32_t n; const char *p = jp_must(j, path); W5In *in = jp_columns_in(j, columns, &n); W5Write *w = jp_options(j, options, &made);
    if (!n) jp_fail(j, VU_E_ARG, "no columns");
    if (OK) jp_w5(j, how == 0 ? w5_write(p, in, n, w, E) : how == 1 ? w5_append(p, in, n, w, &gen, E) : w5_append_columns(p, in, n, w, &gen, E));
    jp_end(j);
    return (jlong)made;
}
FN(jlong) jn_apply(ARGS, jbyteArray path, jobjectArray changes, jobjectArray options) {      /* each Object[]{int[]{op}, byte[] key, long[] rows, Object[] columns} */
    JP; uint64_t made = 0, nx; uint32_t n = jp_count(j, changes); const char *p = jp_must(j, path); W5Write *w = jp_options(j, options, &made);
    W5Op *op = (W5Op *)jp_get(j, (uint64_t)n + 1, sizeof *op);
    for (uint32_t k = 0; k < n && OK; k++) {
        jobjectArray c = (jobjectArray)jp_at(j, changes, (int)k); jobject a = jp_at(j, c, 0), b = jp_at(j, c, 1), r = jp_at(j, c, 2), l = jp_at(j, c, 3);
        const uint32_t *x = jp_ints(j, (jintArray)a, &nx);
        op[k].op = nx ? (int)x[0] : 0; op[k].key = jp_text(j, (jbyteArray)b); op[k].rows = jp_longs(j, (jlongArray)r, &op[k].nrows); op[k].in = jp_columns_in(j, (jobjectArray)l, &op[k].ncols);
        if (op[k].op == W5OP_UPSERT && !op[k].key) jp_fail(j, VU_E_ARG, "an upsert needs the name of the key column");
        if (op[k].op != W5OP_DELETE && !op[k].ncols) jp_fail(j, VU_E_ARG, "a change has no columns");
        if (op[k].op == W5OP_UPDATE && op[k].ncols && op[k].in[0].rows != op[k].nrows) jp_fail(j, VU_E_ARG, "an update needs a row number for every row");
        jp_let(j, a); jp_let(j, b); jp_let(j, r); jp_let(j, l); jp_let(j, c);
    }
    if (OK) jp_w5(j, w5_apply(p, op, n, w, E));
    jp_end(j);
    return (jlong)made;
}
FN(jlong) jn_drop_columns(ARGS, jbyteArray path, jobjectArray names, jobjectArray options) {
    JP; uint64_t made = 0; uint32_t n; const char *p = jp_must(j, path), **c = jp_texts(j, names, &n); W5Write *w = jp_options(j, options, &made);
    if (OK && n) jp_w5(j, w5_drop_columns(p, c, n, w, E));
    jp_end(j);
    return (jlong)made;
}
/* what: 0 compact, 1 drop versions below n, 2 pack versions with n differences, 3 restore version n (scope) */
FN(jlong) jn_maintain(ARGS, jint what, jbyteArray path, jlong n, jbyteArray scope, jobjectArray options) {
    JP; uint64_t made = 0; const char *p = jp_must(j, path), *s = jp_text(j, scope); W5Write *w = jp_options(j, options, &made);
    if (OK) jp_w5(j, what == 0 ? w5_compact(p, w, E) : what == 1 ? w5_versions_drop(p, (uint64_t)n, w, E) : what == 2 ? w5_versions_pack(p, n < 0 || n > UINT32_MAX ? UINT32_MAX : (uint32_t)n, w, E)
        : w5_restore(p, (uint64_t)n, s, w, E));
    jp_end(j);
    return (jlong)made;
}
FN(jobjectArray) jn_versions(ARGS, jbyteArray path) {                /* for each: long[]{version, rows, bytes, time, pending, until}, byte[] what, label, scope */
    JP; W5VersionInfo *v = NULL; uint32_t n = 0; const char *p = jp_must(j, path); jobjectArray a = NULL;
    if (OK) jp_w5(j, w5_versions(p, &v, &n, E));
    if (OK && n < INT32_MAX / 4 && !(a = (*env)->NewObjectArray(env, (jsize)(4 * n), jp_object, NULL))) jp_thrown(j);
    for (uint32_t k = 0; k < n && OK; k++) {
        uint64_t x[6] = {v[k].version, v[k].rows, v[k].bytes, (uint64_t)v[k].time, v[k].pending != 0, (uint64_t)v[k].until};
        jp_put(j, a, (int)(4 * k), jp_values_out(j, 'i', 8, x, 6));
        jp_put(j, a, (int)(4 * k + 1), jp_str(j, v[k].what)); jp_put(j, a, (int)(4 * k + 2), jp_str(j, v[k].label)); jp_put(j, a, (int)(4 * k + 3), jp_str(j, v[k].scope));
    }
    if (v) w5_versions_free(v, n);
    jp_end(j);
    return a;
}
FN(jlongArray) jn_changes_pending(ARGS, jbyteArray path) {           /* changes, bytes */
    JP; uint64_t x[2] = {0, 0}; const char *p = jp_must(j, path);
    if (OK) jp_w5(j, w5_changes_pending(p, &x[0], &x[1], E));
    jlongArray a = OK ? (jlongArray)jp_values_out(j, 'i', 8, x, 2) : NULL;
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_diff(ARGS, jbyteArray path, jlong from, jlong to, jbyteArray scope) {
    JP; WJBuf b = {0}; const char *p = jp_must(j, path), *s = jp_text(j, scope);
    if (OK) jp_w5(j, w5_diff(p, (uint64_t)from, (uint64_t)to, s, &b, E));
    jbyteArray a = jp_json(j, &b);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_scopes(ARGS, jbyteArray path) { JP; WJBuf b = {0}; const char *p = jp_must(j, path); if (OK) jp_w5(j, w5_scopes(p, &b, E)); jbyteArray a = jp_json(j, &b); jp_end(j); return a; }
FN(jlong) jn_import_text(ARGS, jbyteArray source, jbyteArray path, jboolean lines, jobjectArray options) {      /* -> rows */
    JP; W5In *in = NULL; uint32_t n = 0; W5Keep keep = {0}; uint64_t made = 0, rows = 0; const char *s = jp_must(j, source), *p = jp_must(j, path); W5Write *w = jp_options(j, options, &made);
    if (OK) jp_w5(j, (lines ? w5_read_jsonl(s, &in, &n, &keep, E) : w5_read_csv(s, &in, &n, &keep, E)) < 0 || w5_write(p, in, n, w, E));
    if (OK && n) rows = in[0].rows;
    w5b_keep_free(&keep);
    jp_end(j);
    return (jlong)rows;
}
FN(jint) jn_fec(ARGS, jint what, jbyteArray path, jint x) {          /* what: 0 add x percent, 1 count damaged pieces, 2 repair (x 0: only look) */
    JP; uint32_t n = 0; const char *p = jp_must(j, path);
    if (what == 0 && (x < 1 || x > 50)) jp_fail(j, VU_E_ARG, "1 to 50 percent");
    if (OK) jp_w5(j, what == 0 ? w5_fec_add(p, (uint8_t)x, E) : what == 1 ? w5_fec_verify(p, &n, E) : w5_fec_repair(p, x != 0, &n, E));
    jp_end(j);
    return (jint)n;
}
FN(jbyteArray) jn_keygen(ARGS, jbyteArray priv, jbyteArray pub, jbyteArray password) {
    JP; char fp[65] = ""; const char *a = jp_must(j, priv), *b = jp_must(j, pub), *c = jp_text(j, password);
    if (OK) jp_w5(j, w5_keygen(a, b, c, fp, E));
    jbyteArray r = jp_str(j, fp);
    jp_end(j);
    return r;
}
FN(jbyteArray) jn_sign(ARGS, jbyteArray path, jbyteArray priv, jbyteArray sig, jbyteArray password) {
    JP; char out[4096] = ""; const char *a = jp_must(j, path), *b = jp_must(j, priv), *c = jp_text(j, sig), *d = jp_text(j, password);
    if (OK) jp_w5(j, w5_sign(a, b, c, d, out, sizeof out, E));
    jbyteArray r = jp_str(j, out);
    jp_end(j);
    return r;
}
FN(jbyteArray) jn_check_signature(ARGS, jbyteArray path, jbyteArray pub, jbyteArray sig) {
    JP; char fp[65] = ""; const char *a = jp_must(j, path), *b = jp_must(j, pub), *c = jp_text(j, sig);
    if (OK) jp_w5(j, w5_check_sig(a, b, c, fp, E));
    jbyteArray r = jp_str(j, fp);
    jp_end(j);
    return r;
}
FN(jbyteArray) jn_sign_inside(ARGS, jbyteArray path, jbyteArray priv, jbyteArray password, jbyteArray file, jbyteArray time, jlong version) {
    JP; char fp[65] = ""; const char *a = jp_must(j, path), *b = jp_must(j, priv), *c = jp_text(j, password), *d = jp_text(j, file), *e = jp_text(j, time);
    if (OK) jp_w5(j, w5_sign_inside(a, b, c, d, e, version, fp, E));
    jbyteArray r = jp_str(j, fp);
    jp_end(j);
    return r;
}
FN(void) jn_sign_remove(ARGS, jbyteArray path) { JP; const char *p = jp_must(j, path); if (OK) jp_w5(j, w5_sign_remove(p, E)); jp_end(j); }
FN(void) jn_seal(ARGS, jbyteArray path, jbyteArray out, jbyteArray secret, jboolean open) {
    JP; const char *a = jp_must(j, path), *b = jp_must(j, out); const uint8_t *s = jp_secret(j, secret);
    if (OK) jp_w5(j, open ? w5_unseal(a, b, s, E) : w5_seal(a, b, s, E));
    jp_end(j);
}
FN(jbyteArray) jn_version(ARGS) { JP; jbyteArray a = jp_str(j, w5_version()); jp_end(j); return a; }
FN(jlong) jn_capabilities(ARGS) { (void)env; (void)cls; return (jlong)w5_capabilities(); }
FN(jbyteArray) jn_format_name(ARGS, jint id) { JP; jbyteArray a = jp_str(j, w5_format_name((uint8_t)id)); jp_end(j); return a; }

/* ---------------------------------------------------------------- database files (vcol/src/backend/porting/golang/goport.h) */

#define N(s) (s), jp_len(s)
FN(jboolean) jn_is_database(ARGS, jbyteArray path) { JP; const char *p = jp_must(j, path); int is = OK && vdb_is(p) == 1; jp_end(j); return (jboolean)(is != 0); }
FN(jbyteArray) jn_table_address(ARGS, jbyteArray path, jbyteArray database, jbyteArray table) {
    JP; const char *a = jp_must(j, path), *b = jp_must(j, database), *c = jp_must(j, table); char *s = OK ? vdb_address(a, b, c) : NULL;
    if (OK && !s) jp_fail(j, VU_E_ARG, "no such address");
    jbyteArray r = jp_str(j, s);
    free(s); jp_end(j);
    return r;
}
FN(jlong) jn_db_open(ARGS, jbyteArray path, jint wait, jint flags, jlong memory) {
    JP; VgoDb *d = NULL; const char *p = jp_must(j, path);
    if (OK) j->rc = vgo_open(N(p), (uint32_t)wait, flags, &d, E);
    if (OK && memory > 0) vgo_memory(d, (uint64_t)memory);
    jp_end(j);
    return H(d);
}
FN(void) jn_db_close(ARGS, jlong d) { JP; j->rc = vgo_close(P(VgoDb, d), E); jp_end(j); }      /* d is gone also after an error */
FN(void) jn_db_stop(ARGS, jlong d, jboolean on) { (void)env; (void)cls; vgo_stop(P(VgoDb, d), on); }
FN(jlong) jn_db_do(ARGS, jlong d, jint what, jbyteArray a, jbyteArray b, jobjectArray json) {      /* json: NULL, or room for one byte[] */
    JP; VgoOut o = {0}; const char *x = jp_text(j, a), *y = jp_text(j, b); int64_t n = 0;
    if (OK) { j->rc = vgo_do(P(VgoDb, d), what, N(x), N(y), &o, E); n = j->rc; }
    jbyteArray r = jp_out(j, &o);
    if (json) jp_put(j, json, 0, r);
    jp_end(j);
    return n;
}
/* the first `most` rows as vdb_pack_result has them. more[0]: 0, or a handle for the others */
FN(jbyteArray) jn_db_exec(ARGS, jlong d, jbyteArray sql, jbyteArray params, jlong most, jlongArray more) {
    JP; VgoOut o = {0}; VgoRows *r = NULL; uint64_t np; const char *q = jp_must(j, sql); const uint8_t *p = jp_in(j, params, &np);
    if (OK) j->rc = vgo_exec(P(VgoDb, d), N(q), p, np, (uint64_t)most, &o, &r, E);
    jbyteArray a = jp_out(j, &o);
    if (r && (!OK || (*env)->ExceptionCheck(env))) { vgo_rows_free(r); r = NULL; }
    if (r) { jlong h = H(r); (*env)->SetLongArrayRegion(env, more, 0, 1, &h); }
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_rows_next(ARGS, jlong h, jlong most, jbooleanArray last) {
    JP; VgoOut o = {0}; int end = 0;
    j->rc = vgo_next(P(VgoRows, h), (uint64_t)most, &o, &end, E);
    jbyteArray a = jp_out(j, &o);
    if (a) { jboolean x = (jboolean)(end != 0); (*env)->SetBooleanArrayRegion(env, last, 0, 1, &x); }
    jp_end(j);
    return a;
}
FN(void) jn_rows_close(ARGS, jlong h) { (void)env; (void)cls; vgo_rows_free(P(VgoRows, h)); }
FN(jbyteArray) jn_db_doc(ARGS, jlong d, jbyteArray command) {
    JP; VgoOut o = {0}; uint64_t n; const char *c = (const char *)jp_in(j, command, &n); jbyteArray a = NULL;
    j->rc = vgo_doc(P(VgoDb, d), c, n, &o, E);
    if (OK) { a = jp_out(j, &o); jp_end(j); } else { jp_end_with(j, &o); vgo_free(o.p); }
    return a;
}
FN(jbyteArray) jn_convert(ARGS, jboolean in, jbyteArray source, jbyteArray target, jbyteArray options) {
    JP; VgoOut o = {0}; const char *a = jp_must(j, source), *b = jp_must(j, target), *c = jp_text(j, options);
    if (OK) j->rc = in ? vgo_import(N(a), N(b), N(c), &o, E) : vgo_export(N(a), N(b), N(c), &o, E);
    jbyteArray r = jp_out(j, &o);
    jp_end(j);
    return r;
}
FN(void) jn_backup(ARGS, jbyteArray path, jbyteArray target) { JP; const char *a = jp_must(j, path), *b = jp_must(j, target); if (OK) j->rc = vgo_backup(N(a), N(b), E); jp_end(j); }

/* ---- Keys. Its handle is safe for several threads, a session is not */
FN(jlong) jn_key_open(ARGS, jlong d, jint sync, jlong memory) { JP; VdbKeys *r = NULL; j->rc = vgo_key_open(P(VgoDb, d), sync, (uint64_t)memory, &r, E); jp_end(j); return H(r); }
FN(void) jn_key_flush(ARGS, jlong r) { JP; j->rc = vdb_key_flush(P(VdbKeys, r), E); jp_end(j); }
FN(void) jn_key_tick(ARGS, jlong r) { char err[256]; (void)env; (void)cls; vdb_key_tick(P(VdbKeys, r), err, sizeof err); }      /* an error comes again with the next flush */
FN(void) jn_key_close(ARGS, jlong r) {                             /* behind a flush that worked, and with all sessions closed. It is gone also after an error */
    JP; if ((j->rc = vdb_key_close(P(VdbKeys, r), E)) < 0) vdb_key_abandon(P(VdbKeys, r));
    jp_end(j);
}
FN(jlong) jn_conn_open(ARGS, jlong r) { (void)env; (void)cls; return H(vdb_key_connect(P(VdbKeys, r))); }
FN(void) jn_conn_close(ARGS, jlong c) { (void)env; (void)cls; vdb_key_leave(P(VdbKeyConn, c)); }
FN(jbyteArray) jn_conn_run(ARGS, jlong c, jbyteArray words) {        /* words: u32 length and bytes for each. Waits by itself. NULL: no answer */
    JP; VgoOut o = {0}; uint64_t n; const uint8_t *w = jp_in(j, words, &n);
    j->rc = vgo_key(P(VdbKeyConn, c), w, n, &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_conn_mail(ARGS, jlong c) { JP; VgoOut o = {0}; vgo_key_mail(P(VdbKeyConn, c), &o); jbyteArray a = jp_out(j, &o); jp_end(j); return a; }

/* ---------------------------------------------------------------- log and audit trail (vcol/src/backend/porting/tools/logs/logs.h). No crash reports: the JVM uses the signals itself, see vgo_start */

FN(jbyteArray) jn_log(ARGS, jint what, jbyteArray options) {
    JP; VgoOut o = {0}; const char *s = jp_text(j, options);
    if (OK) j->rc = vgo_log(what, s, s ? strlen(s) : 0, &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_work(ARGS, jint what, jbyteArray options) {             /* vcol/src/backend/workers/workport.h */
    JP; VgoOut o = {0}; const char *s = jp_text(j, options);
    if (OK) j->rc = vgo_work(what, s, s ? strlen(s) : 0, &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_family(ARGS, jboolean perms, jbyteArray options) {      /* vcol/src/backend/porting/tools/version/version.h */
    JP; VgoOut o = {0}; const char *s = jp_must(j, options);
    if (OK) j->rc = (perms ? vgo_perms : vgo_versions)(s, strlen(s), &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_fs(ARGS, jbyteArray options, jbyteArray data) {      /* vcol/src/backend/porting/tools/fs/fs.h. data: null, or the bytes to be written */
    JP; VgoOut o = {0}; uint64_t n = 0; const char *s = jp_text(j, options); const uint8_t *d = jp_in(j, data, &n);
    if (OK) j->rc = vgo_fs(s, s ? strlen(s) : 0, d, d ? n : 0, &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
FN(jbyteArray) jn_archive(ARGS, jbyteArray options, jbyteArray data) {      /* vcol/src/backend/porting/tools/archive/archive.h. data: null, or the bytes for "put" */
    JP; VgoOut o = {0}; uint64_t n = 0; const char *s = jp_text(j, options); const uint8_t *d = jp_in(j, data, &n);
    if (OK) j->rc = vgo_archive(s, s ? strlen(s) : 0, d, d ? n : 0, &o, E);
    jbyteArray a = jp_out(j, &o);
    jp_end(j);
    return a;
}
/* The thread of the log is one of C. It joins the JVM as a daemon, which does not keep a program alive, for each batch, and leaves it again: a thread that ends while it is
 * joined is an error of JNI. */
static int jp_join(JNIEnv **env, int *leave) {
    *leave = 0;
    jint rc = (*jp_vm)->GetEnv(jp_vm, (void **)env, JNI_VERSION_1_8);
    if (rc == JNI_OK) return 0;
    JavaVMAttachArgs a = {JNI_VERSION_1_8, (char *)"vcol log", NULL};
    if (rc != JNI_EDETACHED || (*jp_vm)->AttachCurrentThreadAsDaemon(jp_vm, (void **)env, &a) != JNI_OK) return -1;
    *leave = 1;
    return 0;
}
static int jp_log_batch(uintptr_t ctx, uint8_t *json, uint64_t n) {
    JNIEnv *env; int leave, bad;
    if (jp_join(&env, &leave)) return 1;
    jbyteArray a = jp_give(env, json, n);
    if (a) (*env)->CallVoidMethod(env, (jobject)ctx, jp_batch, a);
    bad = (*env)->ExceptionCheck(env);
    if (bad) (*env)->ExceptionClear(env);                              /* VcolLog.Sink tells people about errors; nothing of them goes into C */
    if (a) (*env)->DeleteLocalRef(env, a);
    if (leave) (*jp_vm)->DetachCurrentThread(jp_vm);
    return bad;
}
static void jp_log_done(uintptr_t ctx) {
    JNIEnv *env; int leave;
    if (jp_join(&env, &leave)) return;                                 /* the JVM goes, and the object with it */
    (*env)->DeleteGlobalRef(env, (jobject)ctx);
    if (leave) (*jp_vm)->DetachCurrentThread(jp_vm);
}
FN(void) jn_log_to(ARGS, jobject sink, jbyteArray levels) {
    JP; const char *s = jp_text(j, levels); jobject g = OK ? (*env)->NewGlobalRef(env, sink) : NULL;
    if (OK && !g) jp_fail(j, VU_E_FULL, "out of memory");
    if (OK) j->rc = vcol_port_log_to("java", s, s ? strlen(s) : 0, jp_log_batch, jp_log_done, (uintptr_t)g, E);      /* calls jp_log_done also when it fails */
    jp_end(j);
}

/* a function of Java as a task: ctx is a Workers.Job. It keeps errors by itself */
static int64_t jp_job(uintptr_t ctx, int over, int64_t rc) {
    JNIEnv *env; int leave;
    if (jp_join(&env, &leave)) return VU_E_OTHER;                      /* the JVM goes */
    if (over) (*env)->CallVoidMethod(env, (jobject)ctx, jp_job_over, (jlong)rc); else (*env)->CallVoidMethod(env, (jobject)ctx, jp_job_run);
    const int bad = (*env)->ExceptionCheck(env);
    if (bad) (*env)->ExceptionClear(env);
    if (over) (*env)->DeleteGlobalRef(env, (jobject)ctx);
    if (leave) (*jp_vm)->DetachCurrentThread(jp_vm);
    return bad ? VU_E_OTHER : 0;
}
static int64_t jp_work_run(uintptr_t ctx) { return jp_job(ctx, 0, 0); }
static void jp_work_over(uintptr_t ctx, int64_t rc) { (void)jp_job(ctx, 1, rc); }
FN(jbyteArray) jn_submit(ARGS, jobject job, jbyteArray options) {
    JP; WJBuf b = {0}; jbyteArray a = NULL;
    const char *s = jp_text(j, options); jobject g = OK ? (*env)->NewGlobalRef(env, job) : NULL;
    if (OK && !g) jp_fail(j, VU_E_FULL, "out of memory");
    if (OK && (j->rc = vcol_port_call(s, s ? strlen(s) : 0, 0, jp_work_run, jp_work_over, (uintptr_t)g, &b, E)) < 0) (*env)->DeleteGlobalRef(env, g);
    if (OK) a = jp_give(env, b.p, b.n);
    free(b.p);
    jp_end(j);
    return a;
}

/* ---------------------------------------------------------------- the table of class Native */

#define B "[B"
#define O "[Ljava/lang/Object;"
#define M(name, sig, fn) {(char *)name, (char *)sig, (void *)fn}
static const JNINativeMethod jp_methods[] = {
    M("open", "(" B "J)J", jn_open), M("openSafe", "(" B O B "J" B "I" O B B "J" O ")J", jn_open_safe), M("openSealed", "(" B B ")J", jn_open_sealed), M("boxProgram", "(" B ")V", jn_box_program), M("tableClose", "(J)V", jn_table_close),
    M("tableColumn", "(J" B ")I", jn_table_column), M("tableForm", "(JI)" B, jn_table_form), M("family", "(Z" B ")" B, jn_family),
    M("tableInfo", "(J)" O, jn_table_info), M("tableStats", "(J)[J", jn_table_stats), M("tableVerify", "(J)V", jn_table_verify), M("tableRead", "(J[I[JI)" O, jn_table_read),
    M("tableTake", "(J[I[J)" O, jn_table_take), M("tableFind", "(JI" B B B ")[J", jn_table_find), M("tableFindMany", "(JI" O ")" O, jn_table_find_many), M("tableFilter", "(J" O "Z)[J", jn_table_filter),
    M("tableRowIds", "(JJJ)[J", jn_table_row_ids), M("tableField", "(JIJ" B ")" B, jn_table_field), M("tableFields", "(JI)" B, jn_table_fields), M("tableDump", "(J" B O "[JJI)V", jn_table_dump),
    M("scanOpen", "(J[I[J" O "Z)J", jn_scan_open), M("scanNext", "(JJ[I)" O, jn_scan_next), M("scanSeek", "(JJ)V", jn_scan_seek), M("scanClose", "(J)V", jn_scan_close),
    M("valueOpen", "(JIJ[J)J", jn_value_open), M("valueRead", "(J" B "II)I", jn_value_read), M("valueSeek", "(JJ)V", jn_value_seek), M("valueClose", "(J)V", jn_value_close),
    M("writerOpen", "(" B "I" B "JJ" O ")J", jn_writer_open), M("writerPush", "(J[J" O "Z)V", jn_writer_push), M("writerMore", "(JI" B "I)V", jn_writer_more), M("writerEnd", "(J)V", jn_writer_end),
    M("writerScan", "(JJ)V", jn_writer_scan), M("writerFlush", "(J)V", jn_writer_flush), M("writerFinish", "(J)[J", jn_writer_finish), M("writerAbort", "(J)V", jn_writer_abort),
    M("write", "(I" B O O ")J", jn_write), M("apply", "(" B O O ")J", jn_apply), M("dropColumns", "(" B O O ")J", jn_drop_columns), M("maintain", "(I" B "J" B O ")J", jn_maintain),
    M("versions", "(" B ")" O, jn_versions), M("changesPending", "(" B ")[J", jn_changes_pending), M("diff", "(" B "JJ" B ")" B, jn_diff), M("scopes", "(" B ")" B, jn_scopes),
    M("importText", "(" B B "Z" O ")J", jn_import_text), M("fec", "(I" B "I)I", jn_fec), M("keygen", "(" B B B ")" B, jn_keygen), M("sign", "(" B B B B ")" B, jn_sign),
    M("checkSignature", "(" B B B ")" B, jn_check_signature), M("signInside", "(" B B B B B "J)" B, jn_sign_inside), M("signRemove", "(" B ")V", jn_sign_remove), M("seal", "(" B B B "Z)V", jn_seal),
    M("version", "()" B, jn_version), M("capabilities", "()J", jn_capabilities), M("formatName", "(I)" B, jn_format_name),
    M("isDatabase", "(" B ")Z", jn_is_database), M("tableAddress", "(" B B B ")" B, jn_table_address), M("dbOpen", "(" B "IIJ)J", jn_db_open), M("dbClose", "(J)V", jn_db_close),
    M("dbStop", "(JZ)V", jn_db_stop), M("dbDo", "(JI" B B O ")J", jn_db_do), M("dbExec", "(J" B B "J[J)" B, jn_db_exec), M("rowsNext", "(JJ[Z)" B, jn_rows_next), M("rowsClose", "(J)V", jn_rows_close),
    M("dbDoc", "(J" B ")" B, jn_db_doc), M("convert", "(Z" B B B ")" B, jn_convert), M("backup", "(" B B ")V", jn_backup),
    M("keysOpen", "(JIJ)J", jn_key_open), M("keysFlush", "(J)V", jn_key_flush), M("keysTick", "(J)V", jn_key_tick), M("keysClose", "(J)V", jn_key_close),
    M("connOpen", "(J)J", jn_conn_open), M("connClose", "(J)V", jn_conn_close), M("connRun", "(J" B ")" B, jn_conn_run), M("connMail", "(J)" B, jn_conn_mail),
    M("work", "(I" B ")" B, jn_work), M("archive", "(" B B ")" B, jn_archive), M("fs", "(" B B ")" B, jn_fs), M("submit", "(Lvcol/Workers$Job;" B ")" B, jn_submit), M("log", "(I" B ")" B, jn_log), M("logTo", "(Lvcol/VcolLog$Sink;" B ")V", jn_log_to),
};

static jclass jp_class(JNIEnv *env, const char *name) {
    jclass c = (*env)->FindClass(env, name), g = c ? (jclass)(*env)->NewGlobalRef(env, c) : NULL;
    if (c) (*env)->DeleteLocalRef(env, c);
    return g;
}
JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    JNIEnv *env; (void)reserved;
    jp_vm = vm;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_8) != JNI_OK) return JNI_ERR;
    vgo_start();
    jclass n = NULL, s = NULL, w = NULL;
    if (!(jp_object = jp_class(env, "java/lang/Object")) || !(jp_error = jp_class(env, "vcol/VcolException")) || !(n = (*env)->FindClass(env, "vcol/Native"))
        || !(s = (*env)->FindClass(env, "vcol/VcolLog$Sink")) || !(w = (*env)->FindClass(env, "vcol/Workers$Job"))) return JNI_ERR;
    if (!(jp_error_new = (*env)->GetMethodID(env, jp_error, "<init>", "([BI[B)V")) || !(jp_batch = (*env)->GetMethodID(env, s, "batch", "([B)V"))) return JNI_ERR;
    if (!(jp_job_run = (*env)->GetMethodID(env, w, "run", "()V")) || !(jp_job_over = (*env)->GetMethodID(env, w, "over", "(J)V"))) return JNI_ERR;
    if ((*env)->RegisterNatives(env, n, jp_methods, (jint)(sizeof jp_methods / sizeof *jp_methods)) != JNI_OK) return JNI_ERR;
    return JNI_VERSION_1_8;
}
