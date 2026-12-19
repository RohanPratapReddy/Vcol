/* Makes the version 4 library buildable by setup.py as vcol._v4. It is used through ctypes (vcol/v4.py, vcol/gsrvq.py), not imported. */
#include <Python.h>

static struct PyModuleDef v4_module = {PyModuleDef_HEAD_INIT, "_v4", "VCL9 version 4 reader, writer and codecs (used through ctypes).", -1, NULL, NULL, NULL, NULL, NULL};

PyMODINIT_FUNC PyInit__v4(void) { return PyModule_Create(&v4_module); }
