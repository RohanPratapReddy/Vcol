/* pyport.h: the Python extension module _vcol; the code is pyport.c, the only part of vcol that needs Python.h. setup.py compiles it beside vcol.c.
 * A program that embeds Python can put the module into its interpreter without a file: PyImport_AppendInittab("_vcol", PyInit__vcol) before Py_Initialize. */
#ifndef VCOL_PYPORT_H
#define VCOL_PYPORT_H
#ifndef PY_SSIZE_T_CLEAN
#define PY_SSIZE_T_CLEAN
#endif
#include <Python.h>
#include "../../vcol.h"

PyMODINIT_FUNC PyInit__vcol(void);

#endif
