# Upgrading

What to do between versions.

> **Status:** draft. There has been no release, so there are no steps between two versions yet.

## Before upgrading

1. Make a backup with `vcol backup`, or a package with `vcol pkg`, with the old version.
2. `vcol verify` it.
3. Read the [changelog](CHANGELOG.md).
4. Keep the old program until everything has been tried.

As long as there is no 1.0, also export important tables into another format: `vcol export t.vcol t.csv`.

## Between versions

Close all programs that have the files open; old and new ones should not write to one file in turn. Programs in C have to be compiled again.

If the new version refuses a file, export it with the old one and import it with the new one.

## Going back

An older version may refuse files that a newer one has written. Going back then means the backup, and the changes since then are lost. So try the new version with a copy first.

---

[Back to the overview](README.md)
