"""VCL9 columnar files.

    from vcol import write_table, Table
    write_table({"id": ids, "city": cities}, "t.vcol")
    with Table("t.vcol") as t:
        rows = t.fetch({"city": "lima"})
        city = t.take("city", rows)

Modules: core (reference reader/writer for physical columns), table (logical columns, Table, write_table), stream (bounded-memory writer),
fast (ctypes front end of the C reader), convert (Parquet / Arrow / CSV / JSONL / Excel), cli (the `vcol` command).
"""
from .core import LayoutError
from .fast import available as c_reader_available
from .table import Table, append_stream, append_table, compact, compact_async, write_table

__version__ = "0.9.0"
__all__ = ["c_reader_available", "LayoutError", "Table", "write_table", "append_table", "append_stream", "compact", "compact_async", "__version__"]
