/* jsport.h: the Node.js module vcol.node; the code is jsport.c, and tsport.c for the enums of TypeScript. Beside pyport.c these are the only parts of vcol that need a
 * header of another language (node_api.h). binding.gyp compiles both files and links them with an installed libvcol (pkg-config vcol); index.js puts classes around the
 * calls, index.d.ts gives them types. Install: pnpm install. In a project that has this package as a dependency: pnpm approve-builds, because pnpm runs no build unasked.
 *
 * What Node needs of a C library, and what jsport.c is therefore made of:
 *   - its one thread must not wait: every call is there twice, name() and nameAsync(). Both have the same three parts: read (arguments are copied, in the thread of
 *     JavaScript), run (the library works, for Async in a thread of the workers of the library, and touches nothing of JavaScript), give (the answer, in the thread of JavaScript again);
 *   - memory is collected at any time and in any order: a handle counts who needs it, so a table stays open until its last scan has gone;
 *   - a crossing costs more than a value: a column comes and goes as typed arrays, never as an object for each value.
 * Only Node-API is used (version 8), so one build works with every later Node, and in worker threads. Handles belong to the thread that made them. */
#ifndef VCOL_JSPORT_H
#define VCOL_JSPORT_H
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#ifndef NAPI_VERSION
#define NAPI_VERSION 8
#endif
#include <node_api.h>
#include <vcol.h>
#include <porting/tools/logs/logs.h>
#include <workers/workport.h>
#include <porting/golang/goport.h>               /* its functions take lengths and give packed answers, which is what JavaScript needs too */

/* tsport.c: puts the enums that index.d.ts declares into exports. 0, or -1 with an exception */
int vts_enums(napi_env env, napi_value exports);

#endif
