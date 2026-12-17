"""VCL9 columnar files.

    from vcol import write_table, Table
    write_table({"id": ids, "city": cities}, "t.vcol")
    with Table("t.vcol") as t:
        rows = t.fetch({"city": "lima"})
        rows = t.fetch({"age": vcol.Range(lo=30, hi=39)})     # between, bounds inclusive (lo_open / hi_open exclude them)
        city = t.take("city", rows)

    df = vcol.read("t.vcol", engine="pandas", where={"city": "lima"})      # also "polars", "arrow", "numpy"
    vcol.write(df, "t.vcol")                                          # DataFrame, pyarrow / polars table, dict of arrays

    cols = vcol.load("t.vcol"); blob = vcol.dumps(cols); cols = vcol.loads(blob)    # like json: dicts of arrays, over the C library libvcol (native/vcol.h)

Modules: safety (limits for files you do not trust), lib (load / loads / dump / dumps over libvcol), interop (pandas / polars / pyarrow / DuckDB bridges), core (reference reader/writer for physical columns), table (logical columns, Table, write_table), stream (bounded-memory writer),
fast (ctypes front end of the C reader), convert (Parquet / Arrow / CSV / JSONL / Excel), cli (the `vcol` command).
"""
from .core import DecimalColumn, LayoutError, Range
from .fast import available as c_reader_available
from .interop import read, write
from .lib import dump, dumps, load, loads
from .safety import configure, untrusted
from .container import add_columns, advise, append_chunk, repair
from .table import Table, append_stream, append_table, compact, compact_async, write_table

__version__ = "0.0.0"
MEDIA_TYPE = "application/vnd.vcol"
import mimetypes as _mimetypes  # noqa: E402

_mimetypes.add_type(MEDIA_TYPE, ".vcol")
__all__ = ["c_reader_available", "LayoutError", "Range", "Table", "write_table", "append_table", "append_stream", "append_chunk", "add_columns", "advise", "repair", "compact", "compact_async", "read", "write", "load", "loads", "dump", "dumps", "configure", "untrusted", "MEDIA_TYPE", "__version__"]
