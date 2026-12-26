"""Load the package build script from vcol/src/py/setup.py.

setuptools only auto-executes a setup.py that sits beside pyproject.toml, so this
file stays at the repository root and delegates.
"""
import runpy
from pathlib import Path

runpy.run_path(str(Path(__file__).resolve().parent / "vcol" / "src" / "py" / "setup.py"), run_name="__main__")
