"""vcolio: load and dump tables the way the json module loads and dumps objects.

    import vcolio

    vcolio.dump(df, "prices.vcol")             # a pandas / polars / pyarrow table or a dict of arrays  ->  a file
    df = vcolio.load("prices.vcol")            # file  ->  pandas DataFrame (numpy dict when pandas is not installed)

    data = vcolio.dumps(df)                    # -> bytes, the content of a .vcol file
    df = vcolio.loads(data)

    vcolio.load("prices.vcol", columns=["id", "city"], where={"city": "lima"})   # read only what you need
    vcolio.load("prices.vcol", engine="polars")                                  # "pandas", "polars", "arrow" or "numpy"

Files and bytes are checked completely (headers, checksums, string tables) before anything is returned; damaged input raises
VcolDecodeError (a ValueError), never wrong data. The file format and the readers live in the `vcol` package; this module is the thin,
json-shaped front door. Streams: `fp` may be a path or a binary file object. `loads` and `dumps` go through a temporary file (the reader works
on files); set TMPDIR to choose where.
"""
import os
import tempfile

import vcol
from vcol import interop as _interop
from vcol.convert import ConvertError as _ConvertError
from vcol.core import LayoutError as _LayoutError

__version__ = "0.1.0"
__all__ = ["dump", "dumps", "load", "loads", "open", "read", "write", "VcolError", "VcolDecodeError", "VcolEncodeError"]

_open = open


class VcolError(Exception):
    """Base class of the errors raised here."""


class VcolDecodeError(VcolError, ValueError):
    """The input is not a valid .vcol file (the message says which check failed)."""


class VcolEncodeError(VcolError, ValueError):
    """The object cannot be stored (for example a column type the format does not have)."""


def _engine(engine):
    if engine != "auto":
        return engine
    import importlib.util
    return "pandas" if importlib.util.find_spec("pandas") is not None else "numpy"


def _is_path(fp):
    return isinstance(fp, (str, bytes, os.PathLike))


def dump(obj, fp, *, nan_as_null=True, index=False, skip_unsupported=False, **options):
    """Writes `obj` (pandas / polars / pyarrow table, or a dict of arrays) to `fp`, a path or a binary file object.
    Options: nan_as_null (pandas NaN is stored as null; False keeps NaN values), index (store a pandas index), skip_unsupported (drop columns
    of unsupported types instead of failing), and the writer options of vcol.write_table: level, profile ("default" or "zero"), raw_text, cluster_by."""
    if _is_path(fp):
        _write(obj, os.fspath(fp), nan_as_null, index, skip_unsupported, options)
        return
    data = dumps(obj, nan_as_null=nan_as_null, index=index, skip_unsupported=skip_unsupported, **options)
    fp.write(data)


def dumps(obj, *, nan_as_null=True, index=False, skip_unsupported=False, **options):
    """Like dump, returning the bytes of the file."""
    fd, tmp = tempfile.mkstemp(suffix=".vcol")
    os.close(fd)
    try:
        _write(obj, tmp, nan_as_null, index, skip_unsupported, options)
        with _open(tmp, "rb") as f:
            return f.read()
    finally:
        _remove(tmp)


def _write(obj, path, nan_as_null, index, skip_unsupported, options):
    tmp = f"{path}.part{os.getpid()}"
    try:
        _interop.write(obj, tmp, nan_as_null=nan_as_null, index=index, skip_unsupported=skip_unsupported, **options)
        os.replace(tmp, path)                                      # a failed dump never leaves a half-written file behind
    except _ConvertError as e:
        raise VcolEncodeError(str(e)) from e
    except _LayoutError as e:
        raise VcolEncodeError(str(e)) from e
    finally:
        _remove(tmp)


def load(fp, *, columns=None, where=None, engine="auto", text=None, verify=False, **options):
    """Reads a table from `fp`, a path or a binary file object.
    columns: names to read. where: {column: value} equality filter (None matches nulls); only matching rows are decoded.
    engine: "auto" (pandas if installed, else numpy), "pandas", "polars", "arrow" or "numpy" (dict of arrays).
    text: how strings come back: pandas "object" (default) | "category" | "string"; polars "string" | "dictionary"; arrow "dictionary" | "string".
    verify: check every block, checksum and string table first (the cost of reading the whole file once).
    Raises VcolDecodeError for a damaged or foreign file."""
    if not _is_path(fp):
        return loads(fp.read(), columns=columns, where=where, engine=engine, text=text, verify=verify, **options)
    path = os.fspath(fp)
    try:
        if verify:
            with vcol.Table(path) as t:
                t.verify()
        return _interop.read(path, columns=columns, where=where, engine=_engine(engine), text=text, **options)
    except _LayoutError as e:
        raise VcolDecodeError(str(e)) from e
    except KeyError as e:
        raise VcolDecodeError(f"no such column: {e.args[0]!r}") from e


def loads(data, *, columns=None, where=None, engine="auto", text=None, verify=False, **options):
    """Like load, from bytes (or a bytearray / memoryview)."""
    if isinstance(data, str):
        raise TypeError("the JSON-style 'loads' of vcolio takes bytes, not str")
    fd, tmp = tempfile.mkstemp(suffix=".vcol")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        return load(tmp, columns=columns, where=where, engine=engine, text=text, verify=verify, **options)
    finally:
        _remove(tmp)


def open(path, **kw):                                               # noqa: A001 - mirrors the builtin on purpose, like gzip.open
    """The underlying vcol.Table of a file, for fetch / take / verify / to_arrow (use as a context manager)."""
    try:
        return vcol.Table(os.fspath(path), **kw)
    except _LayoutError as e:
        raise VcolDecodeError(str(e)) from e


read, write = _interop.read, _interop.write


def _remove(path):
    try:
        os.remove(path)
    except FileNotFoundError:
        pass
