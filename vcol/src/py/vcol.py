"""Thin Python wrapper over the compiled `_vcol` C extension (pyport.c + vcol.c)."""

try:
    from . import _vcol
except ImportError:
    import _vcol  # type: ignore

VcolError = _vcol.VcolError
Table = _vcol.Table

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


class VColio:
    """Direct 1-call Python facade over the `_vcol` C library."""

    __slots__ = ("_path", "_profile", "_table")

    def __init__(self, path=None, profile=2):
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

    def row_of(self, col, key):
        return self._ensure_open().row_of(col, key)

    def history(self):
        return self._ensure_open().history()

    def verify(self):
        return self._ensure_open().verify()

    # ---- creator / writer / save / load
    @classmethod
    def create(cls, path, columns, **options):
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

    @staticmethod
    def load_file(path, cols=None, start=0, count=None, threads=0, profile=2):
        return _vcol.load(path, cols, start, count, threads, profile)

    # ---- appender / updater / deleter / compactor
    def append(self, columns, **options):
        self.close()
        return _vcol.append(self._require_path(), columns, options or None)

    def append_columns(self, columns, **options):
        self.close()
        return _vcol.append_columns(self._require_path(), columns, options or None)

    def update(self, start, columns, **options):
        self.close()
        _vcol.update(self._require_path(), start, columns, options or None)

    def delete(self, start, count, **options):
        self.close()
        _vcol.delete(self._require_path(), start, count, options or None)

    def compact(self, **options):
        self.close()
        _vcol.compact(self._require_path(), options or None)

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

    # ---- pandas / numpy / pytorch adapters (lazy imports, zero overhead when unused)
    def to_dataframe(self, cols=None, start=0, count=None, threads=0):
        pd = _imp_pandas()
        return pd.DataFrame(self.read_dict(cols, start, count, threads))

    def to_series(self, col=0, start=0, count=None):
        pd = _imp_pandas()
        name = self.columns()[col] if isinstance(col, int) else col
        return pd.Series(self.read_column(col, start, count), name=name)

    @classmethod
    def from_dataframe(cls, path, df, **options):
        return cls.create(path, {str(c): df[c].tolist() for c in df.columns}, **options)

    def to_numpy(self, col=None, cols=None, start=0, count=None, threads=0, dtype=None):
        np = _imp_numpy()
        if col is not None:
            return np.asarray(self.read_column(col, start, count), dtype=dtype)
        data = self.read_columns(cols, start, count, threads)
        if len(data) == 1:
            return np.asarray(data[0], dtype=dtype)
        return np.column_stack([np.asarray(c, dtype=dtype) for c in data])

    @classmethod
    def from_numpy(cls, path, arr, columns=None, **options):
        if isinstance(arr, dict):
            return cls.create(path, {str(k): v.tolist() for k, v in arr.items()}, **options)
        if arr.ndim == 1:
            name = columns[0] if columns else "c0"
            return cls.create(path, {name: arr.tolist()}, **options)
        names = list(columns) if columns else [f"c{i}" for i in range(arr.shape[1])]
        return cls.create(path, {names[i]: arr[:, i].tolist() for i in range(arr.shape[1])}, **options)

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


def _imp_pandas():
    import pandas as pd
    return pd


def _imp_numpy():
    import numpy as np
    return np


def _imp_torch():
    import torch
    return torch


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


def patch_all():
    """Apply pandas, numpy, and pytorch overrides where installed."""
    return {
        "pandas": patch_pandas(),
        "numpy": patch_numpy(),
        "torch": patch_torch(),
    }


__all__ = [
    "VColio",
    "VcolError",
    "Table",
    "patch_pandas",
    "patch_numpy",
    "patch_torch",
    "patch_all",
    "W5I_NUMBERS", "W5I_DATETIME", "W5I_TEXT", "W5I_CHAR", "W5I_DECIMAL",
    "W5I_LABELS", "W5I_DOCS", "W5I_TABLE", "W5I_ARRAY", "W5I_FILES",
    "W5I_CLIPS", "W5I_URL", "W5I_EMAIL", "W5I_PHONE",
    "W5V_NUMBERS", "W5V_DATETIME", "W5V_DECIMAL", "W5V_CHAR", "W5V_LABELS",
    "W5V_BYTES", "W5V_ARRAY", "W5V_CLIPS",
    "W5T_TEXT", "W5T_JSON", "W5T_YAML", "W5T_AV", "W5T_TABLE", "W5T_DECIMAL",
]
