from .vcol import (
    VColio,
    VcolError,
    Table,
    inspect,
    dump,
    advise,
    verify_file,
    configure,
    untrusted,
    read_vcol,
    patch_pandas,
    patch_numpy,
    patch_torch,
    patch_duckdb,
    patch_all,
)

__version__ = "0.0.0"

__all__ = [
    "VColio",
    "VcolError",
    "Table",
    "inspect",
    "dump",
    "advise",
    "verify_file",
    "configure",
    "untrusted",
    "read_vcol",
    "patch_pandas",
    "patch_numpy",
    "patch_torch",
    "patch_duckdb",
    "patch_all",
    "__version__",
]
