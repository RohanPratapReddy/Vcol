"""Names for temporary files that live next to their destination.

A name built from the process id can be guessed by anyone who can write to the directory, who can then plant a symbolic link there so that the library
overwrites the link's target. A name with 64 random bits cannot be planted in advance."""
import os
import secrets


def temp_path(base, tag):
    """`base` + a dot + tag + the process id + 16 hex digits from the system's secure random source, e.g. data.vcol.compact4242.9f3c1a5be07d2c44"""
    return "%s.%s%d.%s" % (os.fspath(base), tag, os.getpid(), secrets.token_hex(8))
