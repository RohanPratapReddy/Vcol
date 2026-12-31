"""Load the package build script from sdks/python/setup.py.

setuptools only auto-executes a setup.py that sits beside pyproject.toml, so this
file stays at the repository root and delegates.
"""
import runpy
from pathlib import Path

runpy.run_path(str(Path(__file__).resolve().parent / "sdks" / "python" / "setup.py"), run_name="__main__")
