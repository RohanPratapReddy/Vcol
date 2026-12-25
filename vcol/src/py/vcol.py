"""Thin Python wrapper over the compiled `_vcol` C extension (pyport.c + vcol.c)."""
import io
import json
import warnings

try:
    from . import _vcol
except ImportError:
    import _vcol  # type: ignore

VcolError = _vcol.VcolError
Table = _vcol.Table
Db = _vcol.Db                      # a file with many databases and tables
db_init, db_is, db_backup, db_import, db_export = _vcol.db_init, _vcol.db_is, _vcol.db_backup, _vcol.db_import, _vcol.db_export
VCOL_HDR_MAGIC = _vcol.VCOL_HDR_MAGIC
VCOL_HDR_VERSION = _vcol.VCOL_HDR_VERSION

# Input kind constants
W5I_NUMBERS = _vcol.W5I_NUMBERS
W5I_DATETIME = _vcol.W5I_DATETIME
W5I_TEXT = _vcol.W5I_TEXT
W5I_CHAR = _vcol.W5I_CHAR
W5I_DECIMAL = _vcol.W5I_DECIMAL
W5I_LABELS = _vcol.W5I_LABELS
W5I_DOCS = _vcol.W5I_DOCS
W5I_TABLE = _vcol.W5I_TABLE
W5I_ARRAY = _vcol.W5I_ARRAY
W5I_FILES = _vcol.W5I_FILES
W5I_CLIPS = _vcol.W5I_CLIPS
W5I_URL = _vcol.W5I_URL
W5I_EMAIL = _vcol.W5I_EMAIL
W5I_PHONE = _vcol.W5I_PHONE

# Value kind constants
W5V_NUMBERS = _vcol.W5V_NUMBERS
W5V_DATETIME = _vcol.W5V_DATETIME
W5V_DECIMAL = _vcol.W5V_DECIMAL
W5V_CHAR = _vcol.W5V_CHAR
W5V_LABELS = _vcol.W5V_LABELS
W5V_BYTES = _vcol.W5V_BYTES
W5V_ARRAY = _vcol.W5V_ARRAY
W5V_CLIPS = _vcol.W5V_CLIPS

# Type code constants
W5T_TEXT = _vcol.W5T_TEXT
W5T_JSON = _vcol.W5T_JSON
W5T_YAML = _vcol.W5T_YAML
W5T_AV = _vcol.W5T_AV
W5T_TABLE = _vcol.W5T_TABLE
W5T_DECIMAL = _vcol.W5T_DECIMAL


class ArrowColumns:
    """Holds one export for one consumer (the Arrow PyCapsule interface)."""
    def __init__(self, capsules):
        self._capsules = capsules

    def __arrow_c_array__(self, requested_schema=None):
        return self._capsules


class ArrowBatches:
    """Batches of rows for one consumer after another (the Arrow PyCapsule stream interface)."""
    def __init__(self, args, paths):
        self._args, self._paths = args, paths

    def __arrow_c_stream__(self, requested_schema=None):
        return _vcol.arrow_stream(*self._args, paths=self._paths)


class _ValueReader(io.RawIOBase):
    def __init__(self, blob):
        self._b = blob

    def readable(self):
        return True

    def seekable(self):
        return True

    def readinto(self, buf):
        return self._b.readinto(buf)

    def tell(self):
        return self._b.tell()

    def seek(self, at, whence=0):
        at += (0, self._b.tell(), self._b.size())[whence]
        if at < 0:
            raise ValueError("negative seek position")
        return self._b.seek(at)

    def close(self):
        if not self.closed:
            self._b.close()
        super().close()


class VColWriter(_vcol.Writer):
    """write(columns, rows=None), write_arrow(table), write_scan(scan), write_from(...), flush(), finish(), abort()."""
    __slots__ = ()

    def write_from(self, columns, sources, row=None, chunk=1 << 20):
        """One row whose long values come from open binary files or iterables of bytes: sources = {column: source}.
        columns holds the row with empty values in these columns."""
        self.begin(columns, row)
        for col, src in sources.items():
            for piece in iter(lambda: src.read(chunk), b"") if hasattr(src, "read") else src:
                self.more(col, piece)
        self.end()


def _warn(notes):
    for n in notes:
        warnings.warn(n, stacklevel=3)


def _format_of(name):
    ends = {"graphml": "graphml", "mtx": "mtx", "nwk": "newick", "newick": "newick", "tree": "newick", "nex": "nexus", "nexus": "nexus", "nxs": "nexus"}
    parts = name.lower().split(".")
    if len(parts) > 1 and parts[-1] in ("gz", "zst"):
        parts.pop()
    if len(parts) < 2 or parts[-1] not in ends:
        raise ValueError("%s: its name does not say the format" % name)
    return ends[parts[-1]]


def _escaped(attributes, taken, means=("kind",)):
    """An attribute with a name that means something gets a $ before it, as Vcol does it. means: these names have that meaning on purpose, when their values allow it."""
    out = {}
    for k, v in attributes.items():
        if not isinstance(k, str):
            raise TypeError("the name of an attribute is a text, not %r" % (k,))
        out["$" + k if k.lstrip("$") in taken or (k[:1] == "$" and k.lstrip("$") in means) else k] = v
    return out


def _node_link(g):
    about = dict(g.graph)
    own = dict(about.pop("vcol", None) or {}, escaped=True)
    edges, means = [], ("kind", "id") if own.get("edge ids") else ("kind",)
    for e in g.edges(keys=True, data=True) if g.is_multigraph() else g.edges(data=True):
        x = _escaped(e[-1], ("source", "target"), means)
        if g.is_multigraph():
            x["key"] = e[2]
        edges.append(dict(x, source=e[0], target=e[1]))
    return {"directed": g.is_directed(), "multigraph": g.is_multigraph(), "vcol": own, "graph": about, "nodes": [dict(_escaped(a, ("id",)), id=n) for n, a in g.nodes(data=True)], "edges": edges}


def _of_node_link(networkx, d):
    own = d.get("vcol") or {}
    many = d["multigraph"]
    g = getattr(networkx, ("Multi" if many else "") + ("DiGraph" if d["directed"] else "Graph"))()
    g.graph.update(d["graph"])
    kept = {k: v for k, v in own.items() if k not in ("escaped", "numbered")}
    if kept:
        g.graph["vcol"] = kept

    def rest(x, taken):
        return {k[1:] if own.get("escaped") and k[:1] == "$" and k.lstrip("$") in taken and x.get(k[1:]) is None else k: v for k, v in x.items() if v is not None}

    for x in d["nodes"]:
        n = x.pop("id")
        g.add_node(n, **rest(x, ("id", "kind")))
    for x in d["edges"]:
        s, t = x.pop("source"), x.pop("target")
        if many:
            g.add_edge(s, t, x.pop("key", None), **rest(x, ("source", "target", "kind", "id")))
        else:
            g.add_edge(s, t, **rest(x, ("source", "target", "kind", "id")))
    return g


class VColio:
    """Direct 1-call Python facade over the `_vcol` C library."""

    __slots__ = ("_path", "_profile", "_table", "signed_by", "signed")

    def __init__(self, path=None, profile=2):
        self.signed_by = None
        self.signed = {}
        self._path = path
        self._profile = profile
        self._table = None

    def _require_path(self):
        if self._path is None:
            raise ValueError("VColio path is not set")
        return self._path

    def _ensure_open(self):
        if self._table is None:
            self._table = _vcol.open(self._require_path(), self._profile)
        return self._table

    # ---- lifecycle
    def open(self, path=None, profile=None):
        if path is not None:
            self._path = path
        if profile is not None:
            self._profile = profile
        if self._table is not None:
            self._table.close()
        self._table = _vcol.open(self._require_path(), self._profile)
        return self

    def close(self):
        if self._table is not None:
            self._table.close()
            self._table = None

    def __enter__(self):
        self._ensure_open()
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def __len__(self):
        return len(self._ensure_open())

    @property
    def path(self):
        return self._path

    @property
    def rows(self):
        return self._ensure_open().rows

    @property
    def ncols(self):
        return self._ensure_open().ncols

    # ---- reader / parser
    def columns(self):
        return self._ensure_open().columns()

    def schema(self):
        return self._ensure_open().schema()

    def read_column(self, col, start=0, count=None):
        return self._ensure_open().read_column(col, start, count)

    def read_columns(self, cols=None, start=0, count=None, threads=0):
        return self._ensure_open().read_columns(cols, start, count, threads)

    def read_ranges(self, ranges, cols=None, threads=0):
        """Many (start, count) ranges of rows in one call: a list per column, the ranges one after another."""
        return self._ensure_open().read_ranges(ranges, cols, threads)

    def find_many(self, col, keys):
        """The rows of many keys in one pass over the column: a list of row numbers per key."""
        return self._ensure_open().find_many(col, keys)

    def read_dict(self, cols=None, start=0, count=None, threads=0):
        return self._ensure_open().read_dict(cols, start, count, threads)

    def find(self, col, low, high=None):
        return self._ensure_open().find(col, low, high)

    def doc_find(self, col, path, low, high=None):
        return self._ensure_open().doc_find(col, path, low, high)

    def url_find_domain(self, col, domain, suffix=None):
        return self._ensure_open().url_find_domain(col, domain, suffix)

    def phone_find_cc(self, col, calling_code):
        return self._ensure_open().phone_find_cc(col, calling_code)

    def field(self, col, row, path):
        return self._ensure_open().field(col, row, path)

    def fields(self, col):
        return self._ensure_open().fields(col)

    def raw_yaml(self, col, row):
        return self._ensure_open().raw_yaml(col, row)

    def find_node(self, col, row, id, edges=False):
        """The number of the node (edges=True: the edge) of one tree or graph that has this id, or None. Numbers count from 0, as
        the file keeps the nodes and edges of the row."""
        return self._ensure_open().find_node(col, row, id, edges)

    def find_nodes(self, col, id, edges=False):
        """All nodes (edges=True: edges) with this id in all rows: [(row, number)]."""
        return self._ensure_open().find_nodes(col, id, edges)

    def row_of(self, col, key, as_int=False):
        return self._ensure_open().row_of(col, key, as_int)

    def history(self):
        return self._ensure_open().history()

    def inspect(self, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.inspect(self._require_path(), prof)

    def dump(self, out_path, columns=None, where=None, format="csv", limit=-1, row_id=False, escape=False):
        return _vcol.dump(self._require_path(), out_path, columns, where, format, limit, row_id, escape)

    def advise(self):
        return _vcol.advise(self._require_path())

    def verify_file(self):
        return _vcol.verify_file(self._require_path())

    def verify(self):
        self.close()
        _vcol.verify_file(self._require_path())
        return True

    # ---- creator / writer / save / load
    @classmethod
    def create(cls, path, columns, **options):
        """Writes a new file. columns: {name: list, or {"kind": .., "values": ..}}.

        Trees, graphs and state machines ("tree", "graph", "machine") take dicts or JSON texts of the shape in which they are read:
          tree     {"id": .., "kind": .., fields .., "children": [..]}
          graph    {"nodes": [{"id": .., fields ..}], "edges": [{"source": id, "target": id, fields ..}], "directed": True}
          machine  {"states": [{"id": .., "start": True}], "transitions": [{"source": .., "target": .., "event": .., "guard": ..}]}
        with "types": {field: "i8" .. "u64", "f32", "f64", "bool", "text" or "json"} where the values do not say it. Trees and graphs also as arrays for all rows
        together: "ends" with "parent" or "depth"; "node_ends", "edge_ends" with "source", "target" or "start", "other"; and "nodes", "edges": {field: column}.
        Edges with any number of nodes: {.., "edges": [{"members": [{"node": id, "side": "source" or "target" or left out, fields ..}], fields ..}], "hyper": True}, or as arrays
        "member_ends" (one per edge), "member", "side" (0 none, 1 source, 2 target) and "members": {field: column}. All graphs of a column have such edges or none.
        Names of functions in state machines are only names: nothing calls them.

        "index" of a tree, "node_index" and "edge_index" of a graph: an index from ids to nodes and edges, for find_node and
        find_nodes. True: for questions about one row; "all": also about all rows; False: none; "auto" (default): where one
        row has more than 65,536 ids, but not with optimize.

        sharing: equal stretches of values inside trees, graphs and state machines. True (default): stored once
        where the file gets smaller; False: never; "always": wherever there are any.
        """
        _vcol.write(path, columns, options or None)
        return cls(path)

    def write(self, columns, **options):
        self.close()
        _vcol.write(self._require_path(), columns, options or None)
        return self

    def save(self, path=None, columns=None, **options):
        target = path if path is not None else self._require_path()
        self.close()
        if columns is not None:
            _vcol.save(target, columns, options or None)
        elif self._path is not None and target != self._path:
            _vcol.copy_to(self._path, target, options or None)
        else:
            _vcol.compact(self._require_path(), options or None)
        self._path = target
        return self

    def load(self, cols=None, start=0, count=None, threads=0, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.load(self._require_path(), cols, start, count, threads, prof)

    def read_vcol(self, columns=None, lookup=None, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.read_vcol(self._require_path(), columns, lookup, prof)

    def to_duckdb(self, connection=None, lookup=None, columns=None):
        duckdb = _imp_duckdb()
        con = connection if connection is not None else duckdb.default_connection()
        data = self.read_vcol(columns=columns, lookup=lookup)
        _register_vcol_data(con, "vcol", data)
        return con.sql("SELECT * FROM vcol")

    def query(self, sql, lookup=None, connection=None, columns=None):
        duckdb = _imp_duckdb()
        con = connection if connection is not None else duckdb.default_connection()
        data = self.read_vcol(columns=columns, lookup=lookup)
        _register_vcol_data(con, "vcol", data)
        return con.sql(sql)

    @staticmethod
    def load_file(path, cols=None, start=0, count=None, threads=0, profile=2):
        return _vcol.load(path, cols, start, count, threads, profile)

    # ---- appender / updater / deleter / compactor
    def append(self, columns, **options):
        self.close()
        return _vcol.append(self._require_path(), columns, options or None)

    def append_file(self, src, from_fmt=None, **options):
        self.close()
        return _vcol.append_file(self._require_path(), src, from_fmt, options or None)

    def append_columns(self, columns, **options):
        self.close()
        return _vcol.append_columns(self._require_path(), columns, options or None)

    def append_columns_file(self, src, from_fmt=None, **options):
        self.close()
        return _vcol.append_columns_file(self._require_path(), src, from_fmt, options or None)

    def update(self, start, columns, **options):
        self.close()
        return _vcol.update(self._require_path(), start, columns, options or None)

    def update_file(self, start, src, from_fmt=None, **options):
        self.close()
        _vcol.update_file(self._require_path(), start, src, from_fmt, options or None)

    def delete(self, start, count, **options):
        self.close()
        return _vcol.delete(self._require_path(), start, count, options or None)

    def compact(self, **options):
        self.close()
        _vcol.compact(self._require_path(), options or None)

    # ---- Phase 1–4 backend extensions (stats, schema_diff, scan, take, filter, upsert, Arrow C Data)
    @staticmethod
    def version():
        return _vcol.version()

    @staticmethod
    def capabilities():
        return _vcol.capabilities()

    def stats(self, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.stats(self._require_path(), prof)

    def col_info(self, col, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.col_info(self._require_path(), col, prof)

    def schema_diff(self, other_path):
        return _vcol.schema_diff(self._require_path(), other_path)

    def head(self, n=10, cols=None):
        return self.load(cols=cols, start=0, count=n)

    def tail(self, n=10, cols=None):
        total = self.stats()["rows"]
        start = max(0, total - n)
        return self.load(cols=cols, start=start, count=total - start)

    def scan(self, cols=None, batch_size=65536, batch_bytes=0, start=0, count=None, filter=None, match_all=True, version=0, threads=0):
        """Batches of rows as dicts: at most batch_size rows and, when given, about batch_bytes. filter: as in filter().
        The result is an iterator with rows() (the row numbers of the last batch), seek(row) and close()."""
        return _vcol.Scan(self._require_path(), cols, start, count, batch_size, batch_bytes, filter, match_all, self._profile, version, threads)

    def open_value(self, col, row, version=0):
        """One text, document or file as a binary file object that reads only the parts asked for."""
        return io.BufferedReader(_ValueReader(_vcol.Blob(self._require_path(), col, row, self._profile, version)), 1 << 20)

    def writer(self, mode="new", key=None, batch_rows=0, batch_bytes=0, **options):
        """Writes a table in batches. mode: new, append, upsert (needs key), update, delete. As a context manager it finishes at the end and
        aborts on an exception; a new table appears only when it is finished."""
        self.close()
        return VColWriter(self._require_path(), mode, key, batch_rows, batch_bytes, options or None)

    def copy(self, path, cols=None, filter=None, match_all=True, start=0, count=None, version=0, batch_size=0, **options):
        """Copies rows into a new table batch by batch, in memory for one batch only -> number of rows."""
        with self.scan(cols, batch_size, 64 << 20, start, count, filter, match_all, version) as rows, VColWriter(path, options=options or None) as w:
            w.write_scan(rows)
            return w.finish()

    def arrow_stream(self, cols=None, batch_size=65536, batch_bytes=0, start=0, count=None, filter=None, match_all=True, version=0, paths=False):
        """The batches of scan() for any Arrow library (pyarrow.RecordBatchReader.from_stream, polars, DuckDB)."""
        return ArrowBatches((self._require_path(), cols, start, count, batch_size, batch_bytes, filter, match_all, self._profile, version), paths)

    def __arrow_c_stream__(self, requested_schema=None):
        return self.arrow_stream().__arrow_c_stream__()

    def take(self, row_ids, cols=None, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.take(self._require_path(), row_ids, cols, prof)

    def filter(self, preds, match_all=True, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.filter(self._require_path(), preds, match_all, prof)

    def delete_rows(self, row_ids, **options):
        self.close()
        return _vcol.delete_rows(self._require_path(), row_ids, options or None)

    def upsert(self, key_col, columns, **options):
        self.close()
        return _vcol.upsert(self._require_path(), key_col, columns, options or None)

    # ---- changes and versions. Every change takes versioned=True, label=, scope= (a saved name or parts), purge="now" | "later"
    def update_rows(self, rows, columns, **options):
        self.close()
        return _vcol.update_rows(self._require_path(), rows, columns, options or None)

    def apply(self, ops, **options):
        """Many changes as one, all or none: ops are ("append", columns), ("update", rows, columns), ("delete", rows) and
        ("upsert", key, columns). Row numbers are those of the table before the call. Returns the version made or None."""
        made = _vcol.apply(self._require_path(), ops, options or None)
        self.close()
        return made

    def drop_columns(self, names, **options):
        self.close()
        return _vcol.drop_columns(self._require_path(), names, options or None)

    def at(self, version):
        """The table as it was right before change `version`."""
        return Table(self._require_path(), self._profile, version)

    def versions(self):
        return _vcol.versions(self._require_path())

    def versions_drop(self, before, **options):
        self.close()
        _vcol.versions_drop(self._require_path(), before, options or None)

    def versions_pack(self, deep=0, **options):
        """Rewrite all history as small as possible; reading an old value undoes at most `deep` differences (0: 16)."""
        self.close()
        _vcol.versions_pack(self._require_path(), deep, options or None)

    def changes_pending(self):
        return _vcol.changes_pending(self._require_path())

    def diff(self, from_version, to_version=0, scope=None):
        return json.loads(_vcol.diff(self._require_path(), from_version, to_version, scope))

    def restore(self, version, scope=None, **options):
        self.close()
        return _vcol.restore(self._require_path(), version, scope, options or None)

    def scope_save(self, name, parts):
        self.close()
        _vcol.scope_save(self._require_path(), name, parts)

    def scope_drop(self, name):
        self.close()
        _vcol.scope_drop(self._require_path(), name)

    def scopes(self):
        return json.loads(_vcol.scopes(self._require_path()))

    def arrow(self, columns=None, start=0, count=None, paths=False):
        """For any Arrow library. paths=True: a document column becomes a struct with one typed column per path."""
        return ArrowColumns(_vcol.export_arrow_capsule(self._require_path(), columns, start, count, paths=paths))

    def __arrow_c_array__(self, requested_schema=None):
        return _vcol.export_arrow_capsule(self._require_path())

    # ---- multi-format conversions (all backed by C in pyport.c)
    @classmethod
    def from_csv(cls, src, dst, **options):
        _vcol.from_csv(src, dst, options or None)
        return cls(dst)

    def to_csv(self, out_path, columns=None, limit=-1, row_id=False, escape=False):
        return _vcol.to_csv(self._require_path(), out_path, columns, limit, row_id, escape)

    @classmethod
    def from_tsv(cls, src, dst, **options):
        _vcol.from_tsv(src, dst, options or None)
        return cls(dst)

    def to_tsv(self, out_path, columns=None, limit=-1, row_id=False, escape=False):
        return _vcol.to_tsv(self._require_path(), out_path, columns, limit, row_id, escape)

    @classmethod
    def from_json(cls, src, dst, **options):
        _vcol.from_json(src, dst, options or None)
        return cls(dst)

    def to_json(self, out_path, columns=None, limit=-1):
        return _vcol.to_json(self._require_path(), out_path, columns, limit)

    @classmethod
    def from_jsonl(cls, src, dst, **options):
        _vcol.from_jsonl(src, dst, options or None)
        return cls(dst)

    def to_jsonl(self, out_path, columns=None, limit=-1, row_id=False):
        return _vcol.to_jsonl(self._require_path(), out_path, columns, limit, row_id)

    @classmethod
    def from_xlsx(cls, src, dst, **options):
        _vcol.from_xlsx(src, dst, options or None)
        return cls(dst)

    def to_xlsx(self, out_path, columns=None, limit=-1):
        return _vcol.to_xlsx(self._require_path(), out_path, columns, limit)

    @classmethod
    def from_parquet(cls, src, dst, **options):
        _vcol.from_parquet(src, dst, options or None)
        return cls(dst)

    def to_parquet(self, out_path, columns=None, limit=-1, compression="zstd"):
        return _vcol.to_parquet(self._require_path(), out_path, columns, limit, compression)

    @classmethod
    def from_arrow(cls, src, dst, **options):
        _vcol.from_arrow(src, dst, options or None)
        return cls(dst)

    def to_arrow(self, out_path, columns=None, limit=-1):
        return _vcol.to_arrow(self._require_path(), out_path, columns, limit)

    @classmethod
    def from_flatbuffer(cls, src, dst, **options):
        _vcol.from_flatbuffer(src, dst, options or None)
        return cls(dst)

    def to_flatbuffer(self, out_path, columns=None, limit=-1):
        return _vcol.to_flatbuffer(self._require_path(), out_path, columns, limit)

    @staticmethod
    def convert(src, dst, from_fmt=None, to_fmt=None, **options):
        return _vcol.convert(src, dst, from_fmt, to_fmt, options or None)

    # ---- trees and graphs of other programs. Inside the file there is only Vcol's own layout
    @classmethod
    def from_graph(cls, source, path, format=None, append=False, names=None, directed=None, strict=False, **options):
        """Trees or graphs of another program into a file: the column "graph" or "tree", one row for each, and "about" with what belongs to the whole of it.

        source: the name of a file, or its content as bytes; .gz and .zst are opened. format: "graphml", "node-link" (JSON of NetworkX and D3), "mtx" (Matrix Market), "nested" (JSON
        objects with "children"), "newick" or "nexus"; None: by the ending of the name. names: {"id", "source", "target", "nodes", "edges", "children", "name", "length": the name that is
        used there}. directed: where the text does not say it. What had to be changed or left out comes as a warning, or with strict as an error. Nothing in such a file is run or fetched."""
        if not isinstance(source, (bytes, bytearray, memoryview)):
            format = format or _format_of(str(source))
            with open(source, "rb") as f:
                source = f.read()
        elif format is None:
            raise ValueError("bytes need a format")
        _warn(_vcol.graph_in(source, str(path), format, dict(names or {}, directed=directed, strict=strict), append, options or None))
        return cls(path)

    def to_graph(self, format, out_path=None, column=None, row=None, names=None, strict=False):
        """Trees or graphs as a text for other programs: the formats of from_graph, and "dot", "edges", "nodes", "parents" (CSV). column: None is the only one that fits; row: one
        of them, None: all. -> the text, or None when it goes to out_path."""
        text, notes = _vcol.graph_out(self._require_path(), format, column, row or 0, -1 if row is None else 1, dict(names or {}, strict=strict))
        _warn(notes)
        if out_path is None:
            return text.decode("utf-8")
        with open(out_path, "wb") as f:
            f.write(text)

    def graph_arrays(self, column=None, row=None):
        """Trees or graphs as arrays, all rows together or one: a dict that create() and append() take again. Whole numbers are memoryviews, which numpy.asarray takes without a copy;
        fields are {"kind": type, "values": ..}, texts lists. Changes that wait in the file are in it."""
        return _vcol.graph_arrays(self._require_path(), column, row or 0, -1 if row is None else 1)

    @classmethod
    def from_networkx(cls, graphs, path, append=False, **options):
        """One graph of NetworkX, or a list of them, into a file. Attributes become fields: numbers, texts, True and False, None, and lists and dicts of them; anything else is an error."""
        text = "\n".join(json.dumps(_node_link(g)) for g in (graphs if isinstance(graphs, (list, tuple)) else [graphs]))
        return cls.from_graph(text.encode(), path, "node-link", append, **options)

    def to_networkx(self, column=None, row=0):
        """One graph as a graph of NetworkX. Fields without a value are left out. Edges with any number of nodes become nodes with "vcol:edge", which from_networkx turns back."""
        import networkx
        return _of_node_link(networkx, json.loads(self.to_graph("node-link", None, column, row)))

    @classmethod
    def from_scipy(cls, matrix, path, weight="weight", directed=True, append=False, **options):
        """A sparse matrix of SciPy: an edge from its row to its column for each entry that is stored. directed=False: the matrix is symmetric, and its lower half is taken."""
        m = matrix.tocoo()
        n, k = m.shape
        s, d, v = m.row, m.col, m.data
        if not directed:
            if n != k:
                raise ValueError("a matrix without directions is square")
            keep = s >= d
            s, d, v = d[keep], s[keep], v[keep]
        spec = {"kind": "graph", "node_ends": [n if n == k else n + k], "edge_ends": [len(s)], "source": s.astype("int64"), "target": d.astype("int64") + (0 if n == k else n), "directed": bool(directed),
                "edges": {weight: {"kind": {"b": "bool"}.get(v.dtype.kind, v.dtype.kind + str(8 * v.dtype.itemsize)), "values": v}}}
        if n != k:
            spec["node_kind"] = {"kind": "labels", "levels": ["row", "column"], "values": [0] * n + [1] * k}
        if append:
            cls(path).append({"graph": spec}, **options)
            return cls(path)
        return cls.create(path, {"graph": spec}, **options)

    def to_scipy(self, column=None, row=0, weight="weight"):
        """One graph as a sparse matrix of SciPy (coo_array): the field weight of each edge, or 1 without such a field. Edges without a direction stand there both ways."""
        import numpy
        import scipy.sparse
        a = self.graph_arrays(column, row)
        if a["kind"] != "graph" or "source" not in a:
            raise ValueError("a matrix needs a graph whose edges join two nodes")
        s, d, n = numpy.asarray(a["source"]), numpy.asarray(a["target"]), a["node_ends"][0] if len(a["node_ends"]) else 0
        f = a["edges"].get(weight)
        if isinstance(f, dict) and None in f["values"]:
            raise ValueError("%r is null on some edges" % weight)
        v = numpy.asarray(f["values"]) if isinstance(f, dict) and f["kind"] != "json" else numpy.ones(len(s))
        if a["directed"] is not True:
            both = (s != d) & (numpy.ones(len(s), bool) if a["directed"] is False else ~numpy.asarray(a["directed"]))
            s, d, v = numpy.concatenate([s, d[both]]), numpy.concatenate([d, s[both]]), numpy.concatenate([v, v[both]])
        k = a.get("node_kind") or {"levels": [], "values": []}
        k = [k["levels"][c] for c in k["values"]]
        rows = k.count("row")
        if rows and k == ["row"] * rows + ["column"] * (n - rows) and (not len(s) or (s.max() < rows and d.min() >= rows)):
            return scipy.sparse.coo_array((v, (s, d - rows)), shape=(rows, n - rows))
        return scipy.sparse.coo_array((v, (s, d)), shape=(n, n))

    # ---- container / FEC5 / repair
    def is_container(self):
        return _vcol.is_container(self._require_path())

    def state(self):
        return _vcol.state(self._require_path())

    def verify_chain(self):
        return _vcol.verify_chain(self._require_path())

    def repair(self, fix=False, backup=None):
        self.close()
        return _vcol.repair(self._require_path(), fix, backup)

    def fec_add(self, fec_pct=10):
        self.close()
        _vcol.fec_add(self._require_path(), fec_pct)

    def fec_verify(self):
        return _vcol.fec_verify(self._require_path())

    def fec_repair(self, fix=True):
        self.close()
        return _vcol.fec_repair(self._require_path(), fix)

    # ---- signatures
    @staticmethod
    def keygen(private_path, public_path, password=None):
        return _vcol.keygen(private_path, public_path, password)

    def sign(self, private_path, sig_path=None, password=None):
        return _vcol.sign(self._require_path(), private_path, sig_path, password)

    def check_sig(self, public_path, sig_path=None):
        return _vcol.check_sig(self._require_path(), public_path, sig_path)

    def read_verified(self, public_path, sig_path=None):
        """the bytes of the file; the signature was checked on exactly these bytes"""
        return _vcol.read_verified(self._require_path(), public_path, sig_path)

    # ---- DTR5 & runtime helpers
    @staticmethod
    def year_encode(year):
        return _vcol.year_encode(year)

    @staticmethod
    def year_decode(code):
        return _vcol.year_decode(code)

    @staticmethod
    def epoch_to_dt(value, unit=8):
        return _vcol.epoch_to_dt(value, unit)

    @staticmethod
    def dt_to_epoch(dt, unit=8):
        return _vcol.dt_to_epoch(dt, unit)

    @staticmethod
    def configure(limit_mb=None, untrusted=False, no_mmap=None):
        _vcol.configure(limit_mb, untrusted, no_mmap)

    @staticmethod
    def set_no_mmap(flag):
        _vcol.set_no_mmap(flag)

    @staticmethod
    def get_no_mmap():
        return _vcol.get_no_mmap()

    @staticmethod
    def type_name(dtype):
        return _vcol.type_name(dtype)

    @staticmethod
    def format_name(fmt_id):
        return _vcol.format_name(fmt_id)

    @staticmethod
    def format_of(data):
        return _vcol.format_of(data)

    @staticmethod
    def is_vcol_file(path):
        return _vcol.is_vcol_file(path)

    @staticmethod
    def has_vcol_header(data):
        return _vcol.has_vcol_header(data)

    # ---- pandas / numpy / pytorch adapters (lazy imports, zero overhead when unused)
    def to_dataframe(self, cols=None, start=0, count=None, threads=0):
        pd = _imp_pandas()
        return pd.DataFrame(self.read_dict(cols, start, count, threads))

    def to_series(self, col=0, start=0, count=None):
        pd = _imp_pandas()
        name = self.columns()[col] if isinstance(col, int) else col
        return pd.Series(self._array(col, start, count), name=name)

    def _array(self, col, start, count):
        """A number column as an array of the type a list of its values would get, without a Python object per value; other columns as a list."""
        got = self._ensure_open().read_array(col, start, count)
        if got is None or got[0] == "<u8" or got[0] == "<f2":
            return self.read_column(col, start, count)
        np = _imp_numpy()
        kind = got[0][1]
        return np.frombuffer(got[1], dtype="?" if kind == "b" else got[0]).astype("?" if kind == "b" else "f8" if kind == "f" else "i8", copy=False)

    @classmethod
    def from_dataframe(cls, path, df, **options):
        return cls.create(path, {str(c): _values(df[c]) for c in df.columns}, **options)

    def to_numpy(self, col=None, cols=None, start=0, count=None, threads=0, dtype=None):
        np = _imp_numpy()
        if col is not None:
            return np.asarray(self._array(col, start, count), dtype=dtype)
        data = self.read_columns(cols, start, count, threads)
        if len(data) == 1:
            return np.asarray(data[0], dtype=dtype)
        return np.column_stack([np.asarray(c, dtype=dtype) for c in data])

    @classmethod
    def from_numpy(cls, path, arr, columns=None, **options):
        if isinstance(arr, dict):
            return cls.create(path, {str(k): _values(v) for k, v in arr.items()}, **options)
        if arr.ndim == 1:
            name = columns[0] if columns else "c0"
            return cls.create(path, {name: _values(arr)}, **options)
        names = list(columns) if columns else [f"c{i}" for i in range(arr.shape[1])]
        return cls.create(path, {names[i]: _values(arr[:, i]) for i in range(arr.shape[1])}, **options)

    def __array__(self, dtype=None, copy=None):
        np = _imp_numpy()
        arr = self.to_numpy(dtype=dtype)
        return arr.copy() if copy else np.asarray(arr, dtype=dtype)

    def to_tensor(self, col=None, cols=None, start=0, count=None, threads=0, dtype=None, device=None):
        torch = _imp_torch()
        data = self.read_column(col, start, count) if col is not None else self.read_columns(cols, start, count, threads)
        return torch.as_tensor(data, dtype=dtype, device=device)

    @classmethod
    def from_tensor(cls, path, tensor, columns=None, **options):
        if isinstance(tensor, dict):
            return cls.create(path, {str(k): v.detach().cpu().tolist() for k, v in tensor.items()}, **options)
        t = tensor.detach().cpu()
        if t.ndim == 1:
            name = columns[0] if columns else "c0"
            return cls.create(path, {name: t.tolist()}, **options)
        names = list(columns) if columns else [f"c{i}" for i in range(t.shape[1])]
        return cls.create(path, {names[i]: t[:, i].tolist() for i in range(t.shape[1])}, **options)


def _values(v):
    """Numbers stay one block of memory; everything else becomes a list."""
    kind = getattr(getattr(v, "dtype", None), "kind", None)
    if kind in ("b", "i", "u", "f") and v.dtype != "f2" and type(v.dtype).__module__.split(".")[0] == "numpy":
        return _imp_numpy().ascontiguousarray(v)
    if hasattr(v, "notna"):  # pandas marks a missing text as NaN
        v = v.astype(object).where(v.notna(), None)
    return v.tolist()


def _imp_pandas():
    import pandas as pd
    return pd


def _imp_numpy():
    import numpy as np
    return np


def _imp_torch():
    import torch
    return torch


def _imp_duckdb():
    import duckdb
    return duckdb


def _sql_ident(name):
    return '"' + str(name).replace('"', '""') + '"'


def _duckdb_sql_type(values):
    kind = None
    for value in values:
        if value is None:
            continue
        if isinstance(value, bool):
            this = "BOOLEAN"
        elif isinstance(value, int):
            this = "BIGINT"
        elif isinstance(value, float):
            this = "DOUBLE"
        elif isinstance(value, (bytes, bytearray)):
            this = "BLOB"
        else:
            this = "VARCHAR"
        if kind is None:
            kind = this
        elif kind != this:
            return "VARCHAR"
    return kind or "VARCHAR"


def _duckdb_source(data):
    try:
        import pyarrow as pa
        return pa.table(data)
    except Exception:
        pass
    try:
        import pandas as pd
        return pd.DataFrame(data)
    except Exception:
        pass
    try:
        import numpy as np
        arrays = {}
        for key, values in data.items():
            arrays[key] = np.array(values, dtype=object)
        return arrays
    except Exception:
        return data


def _register_vcol_data(con, name, data):
    source = _duckdb_source(data)
    try:
        con.register(name, source)
        return
    except Exception:
        pass
    cols = list(data)
    table = _sql_ident(name)
    if not cols:
        con.execute("CREATE OR REPLACE TABLE %s (dummy INTEGER)" % table)
        return
    defs = ", ".join("%s %s" % (_sql_ident(c), _duckdb_sql_type(data[c])) for c in cols)
    con.execute("CREATE OR REPLACE TABLE %s (%s)" % (table, defs))
    n = len(data[cols[0]])
    if not n:
        return
    insert = "INSERT INTO %s SELECT %s" % (table, ", ".join("unnest(?::%s[])" % _duckdb_sql_type(data[c]) for c in cols))
    for i in range(0, n, 65536):
        con.execute(insert, [data[c][i:i + 65536] for c in cols])


def read_vcol(path, columns=None, lookup=None, profile=2):
    return _vcol.read_vcol(path, columns, lookup, profile)


def patch_pandas():
    """Allow pd.DataFrame(vc), pd.Series(vc), pd.read_vcol(), df.to_vcol(), s.to_vcol()."""
    try:
        pd = _imp_pandas()
    except ImportError:
        return False
    if getattr(pd, "_vcol_patched", False):
        return True

    orig_df_init = pd.DataFrame.__init__
    orig_s_init = pd.Series.__init__

    def _df_init(self, data=None, *args, **kwargs):
        if isinstance(data, VColio):
            data = data.read_dict()
        orig_df_init(self, data, *args, **kwargs)

    def _s_init(self, data=None, *args, **kwargs):
        if isinstance(data, VColio):
            if "name" not in kwargs or kwargs["name"] is None:
                kwargs["name"] = data.columns()[0]
            data = data.read_column(0)
        orig_s_init(self, data, *args, **kwargs)

    def _read_vcol(path, cols=None, start=0, count=None, threads=0, profile=2):
        return pd.DataFrame(_vcol.load(path, cols, start, count, threads, profile))

    def _df_to_vcol(self, path, **options):
        return VColio.from_dataframe(path, self, **options)

    def _s_to_vcol(self, path, **options):
        name = str(self.name) if self.name is not None else "c0"
        return VColio.create(path, {name: self.tolist()}, **options)

    pd.DataFrame.__init__ = _df_init
    pd.Series.__init__ = _s_init
    pd.read_vcol = _read_vcol
    pd.DataFrame.to_vcol = _df_to_vcol
    pd.Series.to_vcol = _s_to_vcol
    pd._vcol_patched = True
    return True


def patch_numpy():
    """Add np.load_vcol() and np.save_vcol() (np.array(vc) works via VColio.__array__)."""
    try:
        np = _imp_numpy()
    except ImportError:
        return False
    if getattr(np, "_vcol_patched", False):
        return True

    def _load_vcol(path, col=None, cols=None, start=0, count=None, threads=0, dtype=None):
        with VColio(path) as vc:
            return vc.to_numpy(col=col, cols=cols, start=start, count=count, threads=threads, dtype=dtype)

    def _save_vcol(path, arr, columns=None, **options):
        return VColio.from_numpy(path, arr, columns=columns, **options)

    np.load_vcol = _load_vcol
    np.save_vcol = _save_vcol
    np._vcol_patched = True
    return True


def patch_torch():
    """Allow torch.tensor(vc), torch.as_tensor(vc), torch.load_vcol(), torch.save_vcol(), t.to_vcol()."""
    try:
        torch = _imp_torch()
    except ImportError:
        return False
    if getattr(torch, "_vcol_patched", False):
        return True

    orig_tensor = torch.tensor
    orig_as_tensor = torch.as_tensor

    def _tensor(data, *args, **kwargs):
        if isinstance(data, VColio):
            return data.to_tensor(dtype=kwargs.get("dtype"), device=kwargs.get("device"))
        return orig_tensor(data, *args, **kwargs)

    def _as_tensor(data, *args, **kwargs):
        if isinstance(data, VColio):
            return data.to_tensor(dtype=kwargs.get("dtype"), device=kwargs.get("device"))
        return orig_as_tensor(data, *args, **kwargs)

    def _load_vcol(path, col=None, cols=None, start=0, count=None, threads=0, dtype=None, device=None):
        with VColio(path) as vc:
            return vc.to_tensor(col=col, cols=cols, start=start, count=count, threads=threads, dtype=dtype, device=device)

    def _save_vcol(path, tensor, columns=None, **options):
        return VColio.from_tensor(path, tensor, columns=columns, **options)

    def _t_to_vcol(self, path, columns=None, **options):
        return VColio.from_tensor(path, self, columns=columns, **options)

    torch.tensor = _tensor
    torch.as_tensor = _as_tensor
    torch.load_vcol = _load_vcol
    torch.save_vcol = _save_vcol
    torch.Tensor.to_vcol = _t_to_vcol
    torch._vcol_patched = True
    return True


def _vcol_view_name(path):
    import hashlib
    digest = hashlib.sha1(os_path_abspath(path).encode("utf-8")).hexdigest()[:16]
    return "_vcol_" + digest


def os_path_abspath(path):
    import os
    return os.path.abspath(path)


def _register_vcol_query(con, query):
    import re
    if not isinstance(query, str):
        return query
    pattern = re.compile(
        r"""read_vcol\s*\(\s*(['"])(.+?)\1\s*\)|(['"])([^'"]+\.vcol)\3""",
        re.IGNORECASE,
    )

    def repl(match):
        path = match.group(2) or match.group(4)
        name = _vcol_view_name(path)
        _register_vcol_data(con, name, read_vcol(path))
        return name

    return pattern.sub(repl, query)


class _VcolDuckConnection:
    """Proxy around a DuckDB connection: sql/execute accept .vcol paths."""

    def __init__(self, con):
        object.__setattr__(self, "_con", con)

    def __getattr__(self, name):
        return getattr(self._con, name)

    def execute(self, query, *args, **kwargs):
        return self._con.execute(_register_vcol_query(self._con, query), *args, **kwargs)

    def sql(self, query, *args, **kwargs):
        return self._con.sql(_register_vcol_query(self._con, query), *args, **kwargs)

    def read_vcol(self, path, lookup=None, columns=None):
        name = _vcol_view_name(path)
        _register_vcol_data(self._con, name, read_vcol(path, columns=columns, lookup=lookup))
        return self._con.sql("SELECT * FROM " + name)


def _wrap_duckdb_connection(con):
    if isinstance(con, _VcolDuckConnection):
        return con
    return _VcolDuckConnection(con)


def patch_duckdb():
    """Let the duckdb package read .vcol files via read_vcol and SQL paths."""
    try:
        duckdb = _imp_duckdb()
    except ImportError:
        return False
    if getattr(duckdb, "_vcol_patched", False):
        return True

    orig_connect = duckdb.connect
    orig_sql = getattr(duckdb, "sql", None)
    orig_execute = getattr(duckdb, "execute", None)

    def connect(*args, **kwargs):
        return _wrap_duckdb_connection(orig_connect(*args, **kwargs))

    def read_vcol_mod(path, lookup=None, columns=None):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.read_vcol(path, lookup=lookup, columns=columns)

    def sql(query, *args, **kwargs):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.sql(query, *args, **kwargs)

    def execute(query, *args, **kwargs):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.execute(query, *args, **kwargs)

    duckdb.connect = connect
    duckdb.read_vcol = read_vcol_mod
    if orig_sql is not None:
        duckdb.sql = sql
    if orig_execute is not None:
        duckdb.execute = execute
    duckdb._vcol_patched = True
    return True


def patch_all():
    """Apply pandas, numpy, pytorch, and duckdb overrides where installed."""
    return {
        "pandas": patch_pandas(),
        "numpy": patch_numpy(),
        "torch": patch_torch(),
        "duckdb": patch_duckdb(),
    }


def inspect(path, profile=2):
    return _vcol.inspect(path, profile)


def dump(path, out_path, columns=None, where=None, format="csv", limit=-1, row_id=False, escape=False):
    return _vcol.dump(path, out_path, columns, where, format, limit, row_id, escape)


def advise(path):
    return _vcol.advise(path)


def verify_file(path):
    return _vcol.verify_file(path)


def configure(limit_mb=None, untrusted=False, no_mmap=None):
    _vcol.configure(limit_mb, untrusted, no_mmap)


def untrusted():
    configure(untrusted=True)


def open_safe(path, keys=None, schema=None, sig_path=None, parts=False, no_nan=False, limits=None, secret=None, file=None, min_version=0):
    """A file from anyone: read into private memory and checked whole, every byte and value of it, before anything is returned.
    Only files written with safe=True pass. keys: public key files, one of which must have signed the file (inside it, see sign_inside, else
    sig_path or path + ".sig"); the fingerprint of the one that did is in .signed_by, and what it signed inside (file, time, version) in .signed. file and
    min_version: the name and the lowest version that must be signed, so that an old or another file of the same signer is refused.
    parts=True: a file written with hashes=True is not read whole: its description is checked now, and every group of rows right when it is read, from a
    copy. Such a file may be larger than the memory; a changed part is found when it is read. secret: 32 bytes, for an encrypted file (seal). schema: [{"name": .., "type": ..}, ..]
    that the columns must have. limits: max_file_bytes (4 GiB), max_rows, max_columns, max_decoded.
    The reader in Rust (no unsafe code) checks the file first, always; C code only ever sees bytes that it accepted.
    What comes back reads from the checked copy and knows no path, so nothing can go around the check."""
    if schema is not None and not isinstance(schema, str):
        schema = json.dumps(schema)
    out = VColio()
    out._table, who, names = _vcol.open_safe(path, keys, schema, sig_path, parts, no_nan, limits, secret, file, min_version)
    out.signed_by = who or None
    out.signed = dict(line.split("=", 1) for line in names.split("\n") if line)
    return out


def sign_inside(path, private_path, file=None, time="now", version=None, password=None):
    """Signs a safe file with a block behind it, and with it a name, a time ("now", "YYYY-MM-DDTHH:MM:SSZ" or None) and a version; returns the fingerprint.
    Up to 8 keys can sign one file; the later ones sign what is there already (file=None, time=None)."""
    return _vcol.sign_inside(path, private_path, file, time, version, password)


def sign_remove(path):
    """Takes the signatures inside a file off."""
    _vcol.sign_remove(path)


def seal(path, out, secret):
    """Encrypts a file (ChaCha20-Poly1305, 32 secret bytes, for example os.urandom(32)). It hides the file; who made it is what a signature says."""
    _vcol.seal(path, out, secret)


def unseal(path, out, secret):
    """Decrypts it again into a file."""
    _vcol.unseal(path, out, secret)


def open_sealed(path, secret):
    """An encrypted file of our own as a table; nothing decrypted is written to the disk. For files from others: open_safe(path, secret=...)."""
    out = VColio()
    out._table = _vcol.open_sealed(path, secret)
    return out


__all__ = [
    "VColio",
    "VcolError",
    "Table",
    "VCOL_HDR_MAGIC",
    "VCOL_HDR_VERSION",
    "inspect",
    "dump",
    "advise",
    "verify_file",
    "configure",
    "untrusted",
    "open_safe",
    "sign_inside", "sign_remove", "seal", "unseal", "open_sealed",
    "read_vcol",
    "patch_pandas",
    "patch_numpy",
    "patch_torch",
    "patch_duckdb",
    "patch_all",
    "W5I_NUMBERS", "W5I_DATETIME", "W5I_TEXT", "W5I_CHAR", "W5I_DECIMAL",
    "W5I_LABELS", "W5I_DOCS", "W5I_TABLE", "W5I_ARRAY", "W5I_FILES",
    "W5I_CLIPS", "W5I_URL", "W5I_EMAIL", "W5I_PHONE",
    "W5V_NUMBERS", "W5V_DATETIME", "W5V_DECIMAL", "W5V_CHAR", "W5V_LABELS",
    "W5V_BYTES", "W5V_ARRAY", "W5V_CLIPS",
    "W5T_TEXT", "W5T_JSON", "W5T_YAML", "W5T_AV", "W5T_TABLE", "W5T_DECIMAL",
]


# ---- what the library does: its log, an audit trail, crash reports. All of it is done in C; VCOL_LOG, VCOL_LOG_DIR, VCOL_AUDIT and VCOL_CRASH work without these calls.

def _log(what, **options):
    return _vcol.log(what, json.dumps({k: v for k, v in options.items() if v is not None}))


def log_start(level=None, dir=None, limits=None, **options):
    """Starts the log: to files in dir, else to stderr. level: "info" or "info,wal=trace". limits: see log_limits. Others: app, sync, queue_slots,
    drop_oldest, hide_names, with_error_text, no_env, no_output."""
    _log(_vcol.LOG_START, level=level, dir=dir if dir is None else str(dir), limits=limits, **options)


def log_stop():
    """Writes what is left and ends the log. It ends by itself with the interpreter."""
    _log(_vcol.LOG_STOP)


def log_flush(timeout=5.0):
    """Returns when all that was logged before is written. Not from inside a logging handler that gets records of vcol."""
    _log(_vcol.LOG_FLUSH, timeout_ms=int(timeout * 1000))


_LEVELS = {"trace": 5, "debug": 10, "info": 20, "warn": 30, "error": 40, "fatal": 50}


def log_to(logger=None, level=None, name="python"):
    """Records of the library go to a logger of Python's logging (none: "vcol"), as record.vcol also with all their fields. Starts the log if
    needed; it cannot be used with sync=True. The handlers run in the thread of the log and hold up neither the library nor the program."""
    import logging
    from datetime import datetime
    target = logger if logger is not None else logging.getLogger("vcol")

    def batch(records):
        for r in json.loads(records):
            no = _LEVELS.get(r["level"], 20)
            if not target.isEnabledFor(no):
                continue
            more = [f"{k}={v}" for k, v in r.get("fields", {}).items()]
            if "code" in r:
                more.append("code=" + r["code"])
            text = " ".join([r["sub"] + ": " + r["msg"], *more])
            rec = target.makeRecord(target.name, no, r.get("file", ""), r.get("line", 0), text, (), None, r.get("func"), {"vcol": r})
            rec.created = datetime.fromisoformat(r["time"].replace("Z", "+00:00")).timestamp()      # when it happened, not when it came here
            rec.msecs = rec.created % 1 * 1000
            target.handle(rec)

    _vcol.log_to(batch, level, name)


def log_level(levels=None):
    """Sets levels ("debug", or "info,wal=trace,sql=off") and returns the level of every subsystem."""
    return json.loads(_log(_vcol.LOG_LEVELS, levels=levels))


def log_limits(max_age_days=None, max_files=None, max_total_bytes=None, max_file_bytes=None, compress_after_days=None):
    """How much the log files may hold; -1: no limit. What is not given stays as it is."""
    _log(_vcol.LOG_LIMITS, max_age_days=max_age_days, max_files=max_files, max_total_bytes=max_total_bytes, max_file_bytes=max_file_bytes, compress_after_days=compress_after_days)


def log_output(to, **options):
    """One more output of a running log: "console" (stdout=), "dir" (dir=), "syslog", "socket" (host=, port=, tcp=) or "database" (path=, documents=); with level= and format=."""
    _log(_vcol.LOG_OUTPUT, to=to, **options)


def log_remove(name):
    """Takes an output away: "console", "file", "syslog", "socket", "database", "python"."""
    _log(_vcol.LOG_REMOVE, name=name)


def log_metrics(text=False):
    """What the library did and how long it took, as a dict or as a table for people."""
    out = _log(_vcol.LOG_METRICS, text=bool(text))
    return out if text else json.loads(out)


def audit_start(path, key=None, password=None, actor=None):
    """From now on every change, signature, encryption and export of this process is written to path, on the disk before the call returns. key: a private key (keygen)
    for signed marks. A fork has to start its own."""
    _log(_vcol.LOG_AUDIT_START, path=str(path), key=key, password=password, actor=actor)


def audit_stop():
    """Signs and closes the audit trail; an error if events are missing in it."""
    _log(_vcol.LOG_AUDIT_STOP)


def audit_event(action, resource=None, actor=None, outcome="ok", **meta):
    """An event of the program itself. An error means that it is not on the disk."""
    _log(_vcol.LOG_AUDIT_EVENT, action=action, resource=resource, actor=actor, outcome=outcome, meta=meta or None)


def audit_sign():
    """Signs now and returns the newest mark. Keep it on another machine: it proves that nothing was cut off behind it."""
    return _log(_vcol.LOG_AUDIT_SIGN)


def audit_verify(path, keys=()):
    """Checks an audit file -> dict; good says whether the chain is whole. keys: files with public keys for the marks."""
    return json.loads(_log(_vcol.LOG_AUDIT_VERIFY, path=str(path), keys=list(keys)))


def crash_to(path=None):
    """A report when the process crashes: into a file, or to stderr. With faulthandler, whichever was started last writes first, then the other one."""
    _log(_vcol.LOG_CRASH_ON, path=path if path is None else str(path))


def crash_off():
    _log(_vcol.LOG_CRASH_OFF)
