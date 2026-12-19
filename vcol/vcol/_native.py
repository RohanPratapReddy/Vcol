"""Finds the built codec libraries: the one `make` writes (vcol/<name>.so) or the one setup.py builds (vcol/<name>.<abi tag>.so or .pyd)."""
import importlib.machinery
import os


def find(*names):
    here = os.path.dirname(os.path.abspath(__file__))
    for name in names:
        for suffix in [".so"] + importlib.machinery.EXTENSION_SUFFIXES:
            path = os.path.join(here, name + suffix)
            if os.path.isfile(path):
                return path
    return None
