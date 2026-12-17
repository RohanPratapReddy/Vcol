"""Settings for files you do not trust.

    vcol.configure(limit=256 << 20, mmap=False)       # or vcol.untrusted()

limit: the largest single decoded column (and full-table result) a reader will allocate, in bytes (default 4 GiB). A file may claim more rows than it holds, so
       without a cap a hostile file can make the reader ask for that much memory. Files that are legitimately larger raise LayoutError("column exceeds the size limit").
mmap:  False reads every file into private memory instead of mapping it. A mapped file that another process truncates raises SIGBUS in the reader, and one that
       is rewritten after its checksums were verified is read in its new state; a private copy has neither problem, at the price of memory equal to the file.

The settings apply to files opened afterwards, in the C reader and in the Python reader. The same two settings can be given in the environment
(VCOL_LIMIT_MB=256, VCOL_NO_MMAP=1) and on the command line (`vcol --untrusted ...`, `vcol --limit-mb 256 ...`).
"""
import ctypes

from . import core

UNTRUSTED_LIMIT = 256 << 20


def _clib():
    from . import fast
    try:
        L = ctypes.CDLL(fast.ext().__file__)
    except (fast.Unavailable, OSError):
        return None
    L.v9_set_default_limit.argtypes = [ctypes.c_uint64]
    L.v9_set_default_limit.restype = None
    L.v9_set_no_mmap.argtypes = [ctypes.c_int]
    L.v9_set_no_mmap.restype = None
    L.v9_get_default_limit.restype = ctypes.c_uint64
    L.v9_get_default_limit.argtypes = []
    L.v9_get_no_mmap.restype = ctypes.c_int
    L.v9_get_no_mmap.argtypes = []
    return L


def configure(limit=None, mmap=None):
    """Sets the cap (bytes, per decoded column) and/or turns memory mapping on or off for files opened from now on; None leaves a setting alone.
    Returns the settings in force: {"limit": bytes, "mmap": bool}."""
    if limit is not None and (not isinstance(limit, int) or isinstance(limit, bool) or limit <= 0):
        raise ValueError("limit must be a positive number of bytes")
    L = _clib()
    if limit is not None:
        core.LIMIT_BYTES = limit
        if L:
            L.v9_set_default_limit(limit)
    if mmap is not None:
        core.NO_MMAP = not mmap
        if L:
            L.v9_set_no_mmap(0 if mmap else 1)
    return {"limit": core.LIMIT_BYTES, "mmap": not core.NO_MMAP}


def untrusted():
    """The settings for a file from an unknown source: a 256 MiB cap per column and no memory mapping."""
    return configure(limit=UNTRUSTED_LIMIT, mmap=False)
