/* javaport.h: the native half of the Java package; the code is javaport.c. Beside pyport.c and the module for Node this is the only part of vcol that needs a header of
 * another language (jni.h). pom.xml compiles it and links it with an installed libvcol (pkg-config vcol). Install: mvn install.
 *
 * What Java needs of a C library, and what javaport.c is therefore made of:
 *   - its strings are UTF-16, and what JNI calls UTF-8 is not UTF-8: every text crosses as byte[], which class Native makes;
 *   - objects move while C runs: arrays are copied, and nothing of Java is held while the library works. A thread in C does not hold up the collector;
 *   - looking up fields costs more than a value: a column crosses as one Object[] of flat arrays (JP_COL_), never as an object for each value;
 *   - an error is an exception: vcol.VcolException with the VU_E_ code. It is thrown on the way out; no function of the library is called while one is pending.
 * A handle is a long. Who may use it when, and that it is closed once, is the task of the classes of Java: this file trusts class Native, which is not public.
 * The functions are bound by table (RegisterNatives) when the library is loaded, so a name or type that does not fit class Native is an error then and not later. */
#ifndef VCOL_JAVAPORT_H
#define VCOL_JAVAPORT_H
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <jni.h>
#include <vcol.h>
#include <porting/tools/logs/logs.h>
#include <workers/workport.h>
#include <porting/golang/goport.h>               /* its functions take lengths and give packed answers, which is what Java needs too */

/* a column: Object[JP_COL_SIZE], in both directions. Class Column has the same numbers */
enum {
    JP_COL_NAME,                                 /* byte[] */
    JP_COL_META,                                 /* int[JP_M_SIZE] */
    JP_COL_VALUES,                               /* byte[], short[], int[], long[], float[] or double[], as JP_M_WIDTH says; NULL: none */
    JP_COL_DATA, JP_COL_OFFSETS,                 /* byte[], long[n + 1]: texts, documents, files; the names of labels */
    JP_COL_VALID,                                /* byte[], 0: null; NULL: no nulls */
    JP_COL_SHAPES,                               /* int[]: JP_M_DIMS numbers for all rows (JP_M_FIXED), or for each */
    JP_COL_FORMATS,                              /* byte[]: of files */
    JP_COL_VIDEO, JP_COL_AUDIO,                  /* columns: of clips */
    JP_COL_KEY, JP_COL_TYPES,                    /* byte[]: of documents and tables, for writing; TYPES: also the form of the last five kinds (w5_form_in in vcol.h), in both directions */
    JP_COL_EXTRA,                                /* double[JP_X_SIZE]: of arrays and clips, for writing; NaN: not set. NULL: none */
    JP_COL_SIZE
};
enum { JP_M_KIND, JP_M_DTYPE, JP_M_ROWS, JP_M_ELEMENT /* 'i' 'u' 'f' 'b' */, JP_M_WIDTH, JP_M_UNIT, JP_M_PLACES, JP_M_DIMS, JP_M_FIXED, JP_M_ORDERED, JP_M_MODE, JP_M_LOSSLESS, JP_M_SIZE };
enum { JP_X_MAX_RMSE, JP_X_SIMILARITY, JP_X_FPS, JP_X_RATE, JP_X_SIZE };
/* the places of enum Column.Kind */
enum { JP_NUMBER, JP_DATETIME, JP_DECIMAL, JP_CHAR, JP_LABELS, JP_TEXT, JP_JSON, JP_YAML, JP_TABLE, JP_FILE, JP_URL, JP_EMAIL, JP_PHONE, JP_ARRAY, JP_CLIPS, JP_STRUCT, JP_ENUM, JP_COMPLEX, JP_FRACTION, JP_BYTES };
/* WriteOptions: Object[]{long[JP_W_SIZE], byte[] clusterBy, byte[] scope, byte[] label, byte[][] hashDirectory, byte[] permissions}. INT64_MIN: as the library has it */
enum { JP_W_LEVEL, JP_W_OPTIMIZE, JP_W_READ_SPEED, JP_W_BUDGET_MS, JP_W_CHUNK_BYTES, JP_W_PARTITION_ROWS, JP_W_THREADS, JP_W_VOCABULARY, JP_W_FILTERS, JP_W_FEC, JP_W_MAX_CHANGES, JP_W_SAFE,
    JP_W_HASHES, JP_W_VERSIONED, JP_W_PURGE_LATER, JP_W_FORGET_ORDER, JP_W_QAT, JP_W_KEEP_DAYS, JP_W_NEW_NAMES, JP_W_VERSIONS_INSIDE, JP_W_LEPTON, JP_W_SIZE };

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved);

#endif
