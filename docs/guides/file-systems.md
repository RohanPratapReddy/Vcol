# File systems in a file

Folders, rights and versions inside one file.

> **Status:** draft for version 0.0.0. The commands were run on Linux, mounting on Linux too. Mounting on Windows and macOS was written and never run.

A file system in a file holds folders and files with rights and versions. It is made for many changes; for something that is packed once take an [archive](archives.md).

## Creating

```bash
vcol fs docs.vcol make
```

`--mode mask16` uses finer rights than Linux knows. `data-files 4G` puts further bytes into files of this size beside it. `vcol cp`, `backup`, `mv`, `pkg` and `vacuum FILE NEW` take them along. `vcol ver` refuses such a file system, because a version is one file.

## Files and folders

```bash
vcol fs docs.vcol put notes /notes         # a file, or a folder with all in it
vcol fs docs.vcol ls /notes
vcol fs docs.vcol cat /notes/plan.md
vcol fs docs.vcol get /notes out
vcol fs docs.vcol mv /notes/a.txt /b.txt
vcol fs docs.vcol rm -r /notes
```

## Rights

```bash
vcol fs docs.vcol user-add anna
vcol fs docs.vcol chmod 640 /b.txt
vcol fs docs.vcol rule /b.txt anna grant read,write
vcol fs docs.vcol why /b.txt anna          # what anna may do there, and why
```

They are kept by Vcol. Whoever can read the file `docs.vcol` itself can get around them; [seal](security.md#seals) it against that.

## Versions

```bash
vcol fs docs.vcol keep 20                  # from now on, the last 20 of each file
vcol fs docs.vcol versions /b.txt
vcol fs docs.vcol restore /b.txt 1
```

## Mounting on Linux, macOS and Windows

```bash
vcol mount docs.vcol folder
vcol mounts
vcol unmount folder
```

| System | Needs | State |
|---|---|---|
| Linux | FUSE | tested |
| macOS | an installed FUSE | written, never run |
| Windows | the feature "Windows Projected File System" | written, never run |

Changes wait in memory for a moment; `fsync` puts them on the disk, and [autosave](autosave.md) says how long they wait at most. `--sync` does it at every write, which is slow.

---

[Back to the overview](README.md)
